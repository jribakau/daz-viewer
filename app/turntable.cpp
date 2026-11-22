#include "app/turntable.hpp"

#include "engine/session/session.hpp"
#include "engine/session/view_presets.hpp"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QMainWindow>
#include <QPushButton>
#include <QSettings>

#include <algorithm>
#include <utility>

namespace fv::app {

namespace {
// The settings' keys for what was last chosen
constexpr char kFramesKey[] = "turntable/frames";
constexpr char kFormatKey[] = "turntable/format";
constexpr char kFolderKey[] = "turntable/folder";
}  // namespace

Turntable::Turntable(QMainWindow& window, session::Session& session, render::Viewport& viewport)
    : StillSequence(window,
                    session,
                    viewport,
                    {.title     = tr("Save Turntable"),
                     .putting   = tr("Turning…"),
                     .stopped   = tr("The turntable stopped after %1: %2."),
                     .cancelled = tr("Turntable cancelled: %1"),
                     .log       = "Turntable"}) {}

void Turntable::dialog() {
  if(running())
    return;
  QSettings settings;
  QDialog   ask(&m_window);
  ask.setWindowTitle(tr("Save Turntable"));
  auto* form   = new QFormLayout(&ask);
  auto* frames = new QComboBox(&ask);
  for(const uint32_t n : kFrameChoices)
    frames->addItem(tr("%1 frames, %2° apart").arg(n).arg(360.0 / double(n), 0, 'g', 3), n);
  frames->setCurrentIndex(std::max(0, frames->findData(settings.value(kFramesKey, kDefaultFrames).toUInt())));
  QComboBox* format = formatBox(settings.value(kFormatKey).toString(), &ask);
  form->addRow(new QLabel(tr("The view turned about its target, each frame refined to its still and saved as a "
                             "numbered file in a folder you pick, at the view's size."),
                          &ask));
  form->addRow(tr("Frames"), frames);
  form->addRow(tr("Format"), format);
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &ask);
  buttons->button(QDialogButtonBox::Ok)->setText(tr("Choose a folder…"));
  form->addRow(buttons);
  connect(buttons, &QDialogButtonBox::accepted, &ask, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, &ask, &QDialog::reject);
  if(ask.exec() != QDialog::Accepted)
    return;
  const QString folder = askFolder(tr("Folder for the turntable's frames"), kFolderKey);
  if(folder.isEmpty())
    return;
  const uint32_t count = frames->currentData().toUInt();
  settings.setValue(kFramesKey, count);
  settings.setValue(kFormatKey, format->currentData());
  start(folder, baseName(tr("turntable")), count, formatOf(*format));
}

void Turntable::start(const QString& folder, const QString& base, uint32_t frames, io::ImageFileFormat format) {
  if(running())
    return;
  m_before = m_session.document().stage.view;
  m_views  = session::turntableViews(m_before, frames);
  begin(folder, base, m_views.size(), format);
}

void Turntable::startWhenDrawn(const QString& folder, uint32_t frames) {
  m_whenDrawnFolder = folder;
  m_whenDrawnFrames = frames;
  waitForScene();
}

void Turntable::put(size_t index) {
  m_session.showView(m_views[index]);  // a camera looked through stays where it is
}

void Turntable::putBack() {
  m_views.clear();
  m_session.showView(m_before);
}

void Turntable::waiting() {
  if(!m_whenDrawnFolder.isEmpty() && sceneShown())
    start(std::exchange(m_whenDrawnFolder, {}), QStringLiteral("turntable"), m_whenDrawnFrames, io::ImageFileFormat::Png);
}

}  // namespace fv::app
