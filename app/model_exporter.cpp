#include "app/model_exporter.hpp"

#include "app/notices.hpp"
#include "engine/core/cancel.hpp"
#include "engine/doc/document.hpp"
#include "engine/session/session.hpp"
#include "engine/session/session_wardrobe.hpp"

#include <nvutils/logger.hpp>

#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QLocale>
#include <QMainWindow>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <memory>
#include <optional>
#include <utility>

namespace fv::app {

namespace {
constexpr char   kFolderKey[]    = "export/folder";  // the settings' key for the folder last exported to
constexpr char   kExtension[]    = ".glb";
constexpr auto   kExportedNote   = std::chrono::seconds(15);  // how long a notice says that a file was written
constexpr double kBytesPerMb     = 1024.0 * 1024.0;
constexpr int    kMostNotesShown = 8;  // a notice lists this many of an export's notes, and how many more

// Whether `prop` is `ancestor` or stands in it, through its parents (a loop of parents is cut)
bool within(const doc::Scene& scene, const doc::Prop& prop, uint32_t ancestor) {
  const doc::Prop* at = &prop;
  for(size_t steps = 0; at && steps <= scene.props.size(); ++steps) {
    if(at->id == ancestor)
      return true;
    at = at->parent == doc::kNoParent ? nullptr : scene.find(at->parent);
  }
  return false;
}

// Whether `prop` is hidden in what is exported: it, or a prop it stands in, is hidden; of a selection's
// props (`root` the selection's), only those below the selection count, so the selection itself is
// exported shown however the scene has it (a loop of parents is cut)
bool hiddenIn(const doc::Scene& scene, const doc::Prop& prop, uint32_t root) {
  const doc::Prop* at = &prop;
  for(size_t steps = 0; at && steps <= scene.props.size(); ++steps) {
    if(root != 0 && at->id == root)
      return false;
    if(!at->shown)
      return true;
    at = at->parent == doc::kNoParent ? nullptr : scene.find(at->parent);
  }
  return false;
}

// Whether `prop` would draw a model of its own once read: a glTF's or a DAZ asset's
bool drawsAModel(const doc::Prop& prop) {
  return prop.kind == doc::Prop::Kind::Model || prop.kind == doc::Prop::Kind::Daz;
}

// A file name of `name`'s, without what Windows doesn't allow in one
QString fileNameOf(QString name) {
  static const QString kNotAllowed = QStringLiteral("\\/:*?\"<>|");
  for(QChar& c : name)
    if(kNotAllowed.contains(c))
      c = QLatin1Char('_');
  name = name.trimmed();
  return name.isEmpty() ? QStringLiteral("scene") : name;
}
}  // namespace

std::vector<io::ExportProp> exportedProps(const doc::Scene& scene, ExportScope scope, uint32_t selected) {
  std::vector<io::ExportProp> out;
  const doc::Prop*            root = scope == ExportScope::Selection ? scene.find(selected) : nullptr;
  if(scope == ExportScope::Selection && !root)
    return out;
  // a selection stands at the file's origin, what stands in it about it (the old app's figure export)
  const glm::mat4 fromWorld = root ? glm::inverse(doc::toWorld(scene, *root)) : glm::mat4(1.0f);
  for(const doc::Prop& prop : scene.props) {
    if(root && !within(scene, prop, root->id))
      continue;
    const bool hidden = hiddenIn(scene, prop, root ? root->id : 0);
    // one hidden when the scene was opened is read once it is shown: until then there is nothing of it
    // to write, which the export says
    if(!prop.model && !(hidden && drawsAModel(prop)))
      continue;
    out.push_back({.name       = prop.name,
                   .model      = prop.model,
                   .pose       = prop.pose,
                   .toWorld    = fromWorld * doc::toWorld(scene, prop),
                   .materials  = prop.materials ? prop.materials->drawn : nullptr,
                   .settleHair = prop.settleHair,
                   .hidden     = hidden,
                   // what a figure wears that the scene hides: written, hidden too (the old app's export)
                   .hiddenSets   = session::hiddenSets(prop),
                   .hiddenLights = session::hiddenLights(prop)});
  }
  return out;
}

ModelExporter::ModelExporter(QMainWindow& window, session::Session& session, std::function<float()> viewAspect)
    : QObject(&window)
    , m_window(window)
    , m_session(session)
    , m_viewAspect(std::move(viewAspect)) {}

ModelExporter::~ModelExporter() {
  m_stop.request_stop();
  m_writer.stop();
}

void ModelExporter::exportDialog() {
  // the version the dialog tells of, held, and what it says of the selection copied: the dialogs below run
  // the event loop, where a load taken in or a file opened puts other versions in its place
  const std::shared_ptr<const doc::Scene> version  = m_session.document().scene;
  const doc::Scene&                       scene    = *version;
  const doc::Prop*                        prop     = scene.find(m_session.selected());
  const uint32_t                          id       = prop ? prop->id : 0;
  const QString                           propName = prop ? QString::fromStdString(prop->name) : QString();
  const auto                              all      = exportedProps(scene, ExportScope::Scene, 0);
  const auto                              writes   = [](const io::ExportProp& p) { return p.model != nullptr; };
  if(std::ranges::none_of(all, writes)) {
    notify(m_window, tr("The scene has nothing drawn to export."));
    return;
  }
  auto chosen = id != 0 ? exportedProps(scene, ExportScope::Selection, id) : std::vector<io::ExportProp>{};
  if(std::ranges::none_of(chosen, writes))
    chosen.clear();
  const auto counts = [](const std::vector<io::ExportProp>& props) {
    const io::ExportStats s = io::exportStats(props);
    return tr("%1 meshes · %2 triangles · %3 materials · %4 textures · %5 bones · %6 lights")
        .arg(s.meshes)
        .arg(QLocale().toString(qulonglong(s.triangles)))
        .arg(s.materials)
        .arg(s.images)
        .arg(s.joints)
        .arg(s.lights);
  };
  QMessageBox box(QMessageBox::Question, tr("Export glTF"),
                  tr("Saves %1 as a binary glTF (.glb) as it looks now: its pose, its shape and its materials, with its "
                     "skeleton and skin weights so it can be posed further in Blender or another tool.")
                      .arg(chosen.empty() ? tr("the scene") : tr("<b>%1</b>, or the whole scene,").arg(propName.toHtmlEscaped())),
                  QMessageBox::Cancel, &m_window);
  QString details = chosen.empty() ?
                        tr("The scene: %1.").arg(counts(all)) :
                        tr("%1: %2.<br>The whole scene: %3.").arg(propName.toHtmlEscaped(), counts(chosen), counts(all));
  details +=
      tr("<br>Textures go into the file as PNGs. A figure's skeleton keeps its rest pose as its bind pose, posed as it "
         "stands; hidden props go in hidden. The scene's light, ground and look are the scene file's to keep.");
  box.setInformativeText(details);
  box.setTextFormat(Qt::RichText);
  QPushButton* sceneButton = box.addButton(tr("Export the whole scene…"), QMessageBox::AcceptRole);
  QPushButton* selectionButton = chosen.empty() ? nullptr : box.addButton(tr("Export %1…").arg(propName), QMessageBox::AcceptRole);
  box.setDefaultButton(selectionButton ? selectionButton : sceneButton);
  box.exec();
  const ExportScope scope = box.clickedButton() == sceneButton ? ExportScope::Scene : ExportScope::Selection;
  if(box.clickedButton() != sceneButton && (!selectionButton || box.clickedButton() != selectionButton))
    return;

  // named for what it holds: the prop, else the document
  const std::string documentName = m_session.documentName();
  const QString     name = scope == ExportScope::Selection ? propName :
                           documentName.empty() ? QStringLiteral("scene") :
                                                  QFileInfo(QString::fromStdString(documentName)).completeBaseName();
  QSettings         settings;
  const QString     folder =
      settings.value(kFolderKey, QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation)).toString();
  QString path = QFileDialog::getSaveFileName(&m_window, tr("Export glTF"),
                                              QDir(folder).filePath(fileNameOf(name) + kExtension), tr("glTF binary (*.glb)"));
  if(path.isEmpty())
    return;
  if(!path.endsWith(QLatin1String(kExtension), Qt::CaseInsensitive))
    path += QLatin1String(kExtension);
  settings.setValue(kFolderKey, QFileInfo(path).absolutePath());
  exportTo(path, scope, id, version);
}

void ModelExporter::exportTo(const QString& path, ExportScope scope, uint32_t selected, std::shared_ptr<const doc::Scene> version) {
  // a version is never changed, so it reads the same on the writer's thread
  if(!version)
    version = m_session.document().scene;
  auto props = std::make_shared<const std::vector<io::ExportProp>>(exportedProps(*version, scope, selected));
  std::optional<io::ExportCamera> camera;
  if(scope == ExportScope::Scene)
    camera = io::ExportCamera{.view = m_session.document().stage.view, .aspect = m_viewAspect ? m_viewAspect() : 1.0f};
  if(!m_unattended)
    m_window.statusBar()->showMessage(tr("Exporting %1…").arg(QDir::toNativeSeparators(path)));
  LOGI("Export glTF: %zu props to %s\n", props->size(), path.toStdString().c_str());
  m_writer.post([this, path, props, camera, version, stop = m_stop.get_token()] {
    const auto       started = std::chrono::steady_clock::now();
    io::ExportResult result;
    try {
      result = io::exportGlb(*props, std::filesystem::path(path.toStdWString()), camera, stop);
    } catch(const core::Cancelled&) {
      return;  // the window is closing: nothing to tell
    } catch(const std::exception& e) {
      result.error = e.what();
    }
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    QMetaObject::invokeMethod(this, [this, path, result = std::move(result), seconds] { report(path, result, seconds); }, Qt::QueuedConnection);
  });
}

void ModelExporter::report(const QString& path, const io::ExportResult& result, double seconds) {
  const QString shown = QDir::toNativeSeparators(path);
  if(!result.ok()) {
    const QString text = tr("%1 couldn't be exported: %2.").arg(shown, QString::fromStdString(result.error));
    if(m_unattended)
      LOGE("Export glTF: %s\n", text.toStdString().c_str());
    else {
      m_window.statusBar()->clearMessage();
      notify(m_window, text, NoticeKind::Error);
    }
    emit finished(false);
    return;
  }
  const QString text = tr("Exported %1: %2 MB, %3 props, %4 triangles, %5 textures, in %6 s")
                           .arg(shown)
                           .arg(double(result.bytes) / kBytesPerMb, 0, 'f', 1)
                           .arg(result.stats.props)
                           .arg(QLocale().toString(qulonglong(result.stats.triangles)))
                           .arg(result.stats.images)
                           .arg(seconds, 0, 'f', 1);
  if(m_unattended) {
    LOGI("Export glTF: %s\n", text.toStdString().c_str());
    for(const std::string& note : result.notes)
      LOGI("Export glTF: %s\n", note.c_str());
  } else {
    m_window.statusBar()->clearMessage();
    if(result.notes.empty())
      notify(m_window, text, NoticeKind::Info, kExportedNote);
    else {
      // what it left out said with it, a warning that stays a while longer
      QStringList lines;
      for(size_t i = 0; i < result.notes.size() && i < size_t(kMostNotesShown); ++i)
        lines << QString::fromStdString(result.notes[i]);
      if(result.notes.size() > size_t(kMostNotesShown))
        lines << tr("and %1 more").arg(result.notes.size() - size_t(kMostNotesShown));
      notify(m_window, tr("%1, but:\n%2").arg(text, lines.join(QLatin1Char('\n'))), NoticeKind::Warning, kExportedNote);
    }
  }
  emit finished(true);
}

}  // namespace fv::app
