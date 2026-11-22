#include "app/image_render.hpp"

#include "app/frame_sequence.hpp"
#include "app/notices.hpp"
#include "app/picture_sizes.hpp"
#include "app/timeline.hpp"
#include "app/turntable.hpp"
#include "engine/render/device.hpp"
#include "engine/render/renderer.hpp"
#include "engine/render/viewport.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QStandardPaths>

#include <algorithm>
#include <iterator>
#include <utility>

namespace fv::app {

namespace {
// The settings' keys for what was last chosen: the size (0 x 0 for the view's, as the old app kept it),
// the format, what was rendered, a turntable's frames, the animation's rate, and the folder
constexpr char kWidthKey[]  = "renderImage/width";
constexpr char kHeightKey[] = "renderImage/height";
constexpr char kFormatKey[] = "renderImage/format";
constexpr char kWhatKey[]   = "renderImage/what";
constexpr char kFramesKey[] = "renderImage/frames";
constexpr char kFpsKey[]    = "renderImage/fps";
constexpr char kFolderKey[] = "renderImage/folder";
// The size first offered, before one was chosen (the old app's export's)
constexpr QSize kFirstSize{1920, 1080};
// The rate the animation's frames are first offered at: film's, the old app's clip sequence's
constexpr int kDefaultFps = 24;
// What a picture's GB and its megapixels are shown to, and a megapixel's pixels
constexpr int    kGbDecimals         = 1;
constexpr int    kMpDecimals         = 1;
constexpr double kPixelsPerMegapixel = 1e6;
// A warning's colour in the dialog
constexpr char kWarningStyle[] = "color: #d9822b;";

// What the dialog renders
enum class What : int { Image, Turntable, Animation };

// The formats offered: PNG first, the old app's labels
struct Format {
  io::ImageFileFormat format;
  const char*         key;  ///< in the settings, and the extension a name gets
  const char*         label;
  const char*         filter;
};
constexpr Format kFormats[] = {
    {io::ImageFileFormat::Png, "png", QT_TRANSLATE_NOOP("fv::app::ImageRender", "PNG (lossless)"),
     QT_TRANSLATE_NOOP("fv::app::ImageRender", "PNG image (*.png)")},
    {io::ImageFileFormat::Jpeg, "jpg", QT_TRANSLATE_NOOP("fv::app::ImageRender", "JPEG"),
     QT_TRANSLATE_NOOP("fv::app::ImageRender", "JPEG image (*.jpg *.jpeg)")},
    {io::ImageFileFormat::Exr, "exr", QT_TRANSLATE_NOOP("fv::app::ImageRender", "EXR (HDR, linear)"),
     QT_TRANSLATE_NOOP("fv::app::ImageRender", "OpenEXR image, linear HDR (*.exr)")},
};

double gbOf(uint64_t bytes) {
  return double(bytes) / render::kBytesPerGb;
}
}  // namespace

ImageRender::ImageRender(QMainWindow&      window,
                         session::Session& session,
                         render::Viewport& viewport,
                         render::Device&   device,
                         Turntable&        turntable,
                         FrameSequence&    frames,
                         Reads             reads)
    : StillSequence(window,
                    session,
                    viewport,
                    {.title     = tr("Render Image"),
                     .putting   = tr("Rendering…"),
                     .stopped   = tr("%1 couldn't be rendered: %2."),
                     .cancelled = tr("Image render cancelled: %1 wasn't saved"),
                     .log       = "Render image"})
    , m_device(device)
    , m_turntable(turntable)
    , m_frames(frames)
    , m_reads(std::move(reads)) {}

render::PictureRoom ImageRender::roomFor(QSize size) const {
  const VkExtent2D              wanted   = render::pictureWithin(uint32_t(size.width()), uint32_t(size.height()));
  const render::Viewport::Stats stats    = m_viewport.stats();
  const render::RenderSettings  settings = m_reads.settings ? m_reads.settings() : render::RenderSettings{};
  const bool                    rains = m_session.document().stage.surroundings.rain.rate() > 0.0f;  // its images too
  const uint64_t now = render::Renderer::pictureBytes({stats.pictureWidth, stats.pictureHeight}, settings, rains);
  return render::roomForPicture(render::Renderer::pictureBytes(wanted, settings, rains), now, m_device.memoryBudget());
}

void ImageRender::dialog() {
  if(running() || m_turntable.running() || m_frames.running())
    return;
  QSettings settings;
  QDialog   ask(&m_window);
  ask.setWindowTitle(tr("Render Image"));
  auto* form = new QFormLayout(&ask);

  // the view's size, in the frame guide's shape when the view is composed for one
  const auto viewSize = [this] {
    const render::Viewport::Stats stats = m_viewport.stats();
    const QSize                   view  = stats.width > 0 ? QSize(int(stats.width), int(stats.height)) : kFirstSize;
    return framedSize(view, m_reads.frameAspect ? m_reads.frameAspect() : 0.0f);
  };
  const int  keptWidth  = settings.value(kWidthKey, kFirstSize.width()).toInt();
  const int  keptHeight = settings.value(kHeightKey, kFirstSize.height()).toInt();
  bool       useView    = keptWidth == 0 || keptHeight == 0;
  QSize      typed      = useView ? kFirstSize : QSize(keptWidth, keptHeight);
  const auto size       = [&] { return useView ? viewSize() : typed; };

  auto* preset = new QComboBox(&ask);
  for(const SizePreset& p : kSizePresets)
    preset->addItem(tr(p.label));
  auto* width  = new QSpinBox(&ask);
  auto* height = new QSpinBox(&ask);
  for(QSpinBox* side : {width, height}) {
    side->setRange(int(render::kLeastPictureSide), int(render::kMostPictureSide) * 2);
    side->setKeyboardTracking(false);  // taken once typed: a side half typed isn't a size
  }
  auto* lock = new QCheckBox(tr("Lock"), &ask);
  lock->setChecked(true);
  lock->setToolTip(tr("Keep the shape when one side is typed"));
  auto* sides = new QHBoxLayout;
  sides->addWidget(width, 1);
  sides->addWidget(new QLabel(QStringLiteral("×"), &ask));
  sides->addWidget(height, 1);
  sides->addWidget(lock);

  auto* format = new QComboBox(&ask);
  for(const Format& f : kFormats)
    format->addItem(tr(f.label), QLatin1String(f.key));
  format->setCurrentIndex(std::max(0, format->findData(settings.value(kFormatKey).toString())));
  format->setToolTip(
      tr("EXR keeps the light itself: the denoised image with the exposure and white balance, linear half "
         "floats with nothing clipped, before the tone curve and the grading, for compositing or grading "
         "elsewhere"));

  auto* what = new QComboBox(&ask);
  what->addItem(tr("One image"), int(What::Image));
  what->addItem(tr("Turntable"), int(What::Turntable));
  const bool animated = m_session.animated();
  what->addItem(animated ? tr("Animation frames") : tr("Animation frames (nothing moves)"), int(What::Animation));
  if(!animated)  // nothing moves: no frames to save
    if(auto* items = qobject_cast<QStandardItemModel*>(what->model()))
      items->item(int(What::Animation))->setEnabled(false);
  what->setCurrentIndex(std::max(0, what->findData(settings.value(kWhatKey, int(What::Image)).toInt())));
  if(!animated && what->currentData().toInt() == int(What::Animation))
    what->setCurrentIndex(0);

  auto* frames = new QComboBox(&ask);
  for(const uint32_t n : Turntable::kFrameChoices)
    frames->addItem(tr("%1 (%2° apart)").arg(n).arg(360.0 / double(n), 0, 'g', 3), n);
  frames->setCurrentIndex(std::max(0, frames->findData(settings.value(kFramesKey, Turntable::kDefaultFrames).toUInt())));
  frames->setToolTip(tr("Views around the camera's target, turning about the vertical; the first is the view now"));
  auto* fps = new QComboBox(&ask);
  for(const int n : kFrameRates)
    fps->addItem(tr("%1 fps").arg(n), n);
  fps->setCurrentIndex(std::max(0, fps->findData(settings.value(kFpsKey, kDefaultFps).toInt())));
  fps->setToolTip(tr("The timeline's frames at this rate, from its start"));

  auto* note = new QLabel(&ask);
  note->setWordWrap(true);
  auto* tooBig = new QLabel(&ask);
  tooBig->setWordWrap(true);
  tooBig->setStyleSheet(QLatin1String(kWarningStyle));
  auto* memory = new QLabel(&ask);
  memory->setWordWrap(true);
  memory->setStyleSheet(QLatin1String(kWarningStyle));

  form->addRow(tr("Size"), preset);
  form->addRow(tr("Width × height"), sides);
  form->addRow(tr("Format"), format);
  form->addRow(tr("Render"), what);
  form->addRow(tr("Frames"), frames);
  form->addRow(tr("Frame rate"), fps);
  form->addRow(note);
  form->addRow(tooBig);
  form->addRow(memory);
  auto*        buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &ask);
  QPushButton* go      = buttons->button(QDialogButtonBox::Ok);
  form->addRow(buttons);
  connect(buttons, &QDialogButtonBox::accepted, &ask, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &ask, &QDialog::reject);

  // everything shown again from the choices
  bool       showing = false;
  const auto show    = [&] {
    showing          = true;
    const QSize s    = size();
    const auto  kind = What(what->currentData().toInt());
    preset->setCurrentIndex(int(presetOf(s, useView).value_or(0)));
    if(!useView && !presetOf(s, false)) {  // the old app's Custom
      if(preset->findText(tr("Custom")) < 0)
        preset->addItem(tr("Custom"));
      preset->setCurrentIndex(preset->findText(tr("Custom")));
    } else if(const int custom = preset->findText(tr("Custom")); custom >= 0)
      preset->removeItem(custom);
    width->setValue(s.width());
    height->setValue(s.height());
    form->setRowVisible(frames, kind == What::Turntable);
    form->setRowVisible(fps, kind == What::Animation);
    const VkExtent2D made = render::pictureWithin(uint32_t(s.width()), uint32_t(s.height()));
    const int count = kind == What::Turntable ? frames->currentData().toInt() :
                      kind == What::Animation ? sequenceFrames(m_session.timelineEnd(), float(fps->currentData().toInt())) :
                                                1;
    QString text = tr("Path traced, the still left to refine first. The framing follows the image's shape around the "
                      "current camera. %1 MP.")
                       .arg(double(made.width) * double(made.height) / kPixelsPerMegapixel, 0, 'f', kMpDecimals);
    if(kind != What::Image)
      text += QLatin1Char(' ')
              + tr("%n numbered file(s) go into a folder you pick; each frame refines to its still first.", nullptr, count);
    note->setText(text);
    const bool shrunk = int(made.width) != s.width() || int(made.height) != s.height();
    tooBig->setText(shrunk ? tr("The renderer takes at most %1 pixels a side; the image is made %2 × %3, its shape kept.")
                                 .arg(render::kMostPictureSide)
                                 .arg(made.width)
                                 .arg(made.height) :
                             QString());
    tooBig->setVisible(shrunk);
    const render::PictureRoom room = roomFor(s);
    memory->setText(room.fits ? QString() :
                                tr("This size needs about %1 GB more of GPU memory and %2 GB is free: it can't be "
                                   "rendered. Free memory (fewer figures, another program's) or pick a smaller size.")
                                    .arg(gbOf(room.more), 0, 'f', kGbDecimals)
                                    .arg(gbOf(room.available), 0, 'f', kGbDecimals));
    memory->setVisible(!room.fits);
    go->setEnabled(room.fits && count > 0);
    go->setText(kind == What::Image ? tr("Render and save…") : tr("Render %n frame(s)…", nullptr, count));
    ask.adjustSize();
    showing = false;
  };
  connect(preset, &QComboBox::currentIndexChanged, &ask, [&](int index) {
    if(showing || index < 0 || size_t(index) >= std::size(kSizePresets))
      return;
    const SizePreset& p = kSizePresets[size_t(index)];
    useView             = p.view();
    if(!useView)
      typed = QSize(int(p.width), int(p.height));
    show();
  });
  connect(width, &QSpinBox::valueChanged, &ask, [&](int value) {
    if(showing)
      return;
    typed   = withWidth(size(), value, lock->isChecked());
    useView = false;
    show();
  });
  connect(height, &QSpinBox::valueChanged, &ask, [&](int value) {
    if(showing)
      return;
    typed   = withHeight(size(), value, lock->isChecked());
    useView = false;
    show();
  });
  for(QComboBox* box : {what, frames, fps})
    connect(box, &QComboBox::currentIndexChanged, &ask, [&] {
      if(!showing)
        show();
    });
  show();
  if(ask.exec() != QDialog::Accepted)
    return;

  // kept as the old app kept them: the view's size as 0 x 0
  const QSize   chosen = size();
  const Format& f      = kFormats[size_t(std::max(0, format->currentIndex()))];
  const auto    kind   = What(what->currentData().toInt());
  settings.setValue(kWidthKey, useView ? 0 : chosen.width());
  settings.setValue(kHeightKey, useView ? 0 : chosen.height());
  settings.setValue(kFormatKey, QLatin1String(f.key));
  settings.setValue(kWhatKey, int(kind));
  settings.setValue(kFramesKey, frames->currentData());
  settings.setValue(kFpsKey, fps->currentData());
  const VkExtent2D made = render::pictureWithin(uint32_t(chosen.width()), uint32_t(chosen.height()));
  const QSize      madeSize(int(made.width), int(made.height));

  if(kind == What::Image) {
    const QString folder =
        settings.value(kFolderKey, QStandardPaths::writableLocation(QStandardPaths::PicturesLocation)).toString();
    const QString name = pictureFileName(m_reads.shows ? m_reads.shows() : QString(), madeSize,
                                         QDateTime::currentDateTime(), QLatin1String(f.key));
    QString path = QFileDialog::getSaveFileName(&m_window, tr("Render Image"), QDir(folder).filePath(name), tr(f.filter));
    if(path.isEmpty())
      return;
    if(!io::imageFileFormatOf(path.toStdWString()))
      path += QLatin1Char('.') + QLatin1String(f.key);
    settings.setValue(kFolderKey, QFileInfo(path).absolutePath());
    render(path, madeSize);
    return;
  }
  // a sequence at the size: the memory checked as for one picture
  if(const render::PictureRoom room = roomFor(madeSize); !room.fits) {
    notify(m_window,
           tr("A %1 × %2 picture needs about %3 GB more of GPU memory and %4 GB is free.")
               .arg(made.width)
               .arg(made.height)
               .arg(gbOf(room.more), 0, 'f', kGbDecimals)
               .arg(gbOf(room.available), 0, 'f', kGbDecimals),
           NoticeKind::Error);
    return;
  }
  if(kind == What::Turntable) {
    const QString folder = askFolder(tr("Folder for the turntable's frames"), kFolderKey);
    if(folder.isEmpty())
      return;
    m_turntable.setPictureSize(madeSize);
    m_turntable.start(folder, baseName(tr("turntable")), frames->currentData().toUInt(), f.format);
    return;
  }
  const QString folder = askFolder(tr("Folder for the animation's frames"), kFolderKey);
  if(folder.isEmpty())
    return;
  const float end   = m_session.timelineEnd();
  const int   count = sequenceFrames(end, float(fps->currentData().toInt()));
  m_frames.setPictureSize(madeSize);
  m_frames.start(folder, baseName(tr("animation")), sequenceTimes(0, count - 1, end, count), f.format);
}

bool ImageRender::render(const QString& path, QSize size) {
  if(running() || m_turntable.running() || m_frames.running())
    return false;
  const std::optional<io::ImageFileFormat> format = io::imageFileFormatOf(path.toStdWString());
  const VkExtent2D made = render::pictureWithin(uint32_t(std::max(0, size.width())), uint32_t(std::max(0, size.height())));
  const auto told = [this](const QString& text) {
    if(unattended())
      LOGE("Render image: %s\n", text.toStdString().c_str());
    else
      notify(m_window, text, NoticeKind::Error);
    emit finished(0, true);
  };
  if(!format) {
    told(tr("%1 couldn't be rendered: its name doesn't end in .png, .jpg or .exr.").arg(QDir::toNativeSeparators(path)));
    return false;
  }
  if(!m_viewport.running() || !m_viewport.failure().empty()) {
    told(tr("%1 couldn't be rendered: the viewport isn't drawing.").arg(QDir::toNativeSeparators(path)));
    return false;
  }
  // the GPU's memory checked first, as a scene's build checks it
  const QSize               madeSize(int(made.width), int(made.height));
  const render::PictureRoom room = roomFor(madeSize);
  if(!room.fits) {
    told(tr("A %1 × %2 picture needs about %3 GB more of GPU memory and %4 GB is free: free memory (fewer figures, "
            "another program's) or pick a smaller size.")
             .arg(made.width)
             .arg(made.height)
             .arg(gbOf(room.more), 0, 'f', kGbDecimals)
             .arg(gbOf(room.available), 0, 'f', kGbDecimals));
    return false;
  }
  setPictureSize(madeSize);
  beginOne(path, *format);
  return true;
}

void ImageRender::renderWhenDrawn(const QString& path, QSize size) {
  m_whenDrawnPath = path;
  m_whenDrawnSize = size;
  waitForScene();
}

void ImageRender::put(size_t) {
  // nothing moves: the view sent again, so the frame presented next is counted as the picture's
  m_session.showView(m_session.document().stage.view);
}

void ImageRender::waiting() {
  if(!m_whenDrawnPath.isEmpty() && sceneShown())
    render(std::exchange(m_whenDrawnPath, {}), m_whenDrawnSize);
}

}  // namespace fv::app
