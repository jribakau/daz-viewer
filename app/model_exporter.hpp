#pragma once

#include "engine/core/worker.hpp"
#include "engine/io/gltf_export.hpp"

#include <QObject>
#include <QString>

#include <functional>
#include <memory>
#include <stop_token>
#include <vector>

class QMainWindow;

namespace fv::doc {
struct Scene;
}
namespace fv::session {
class Session;
}

namespace fv::app {

/// What an export takes: the whole scene, or the selected prop with every prop standing in it
enum class ExportScope : uint8_t { Scene, Selection };

/// The props of `scene` an export of `scope` writes (`selected` the selection's prop, doc::Prop::id):
/// those that have a model, each posed, placed and with the materials it is drawn with; one hidden (it,
/// or a prop it stands in) marked so, which the file keeps hidden (the old app's KHR_node_visibility),
/// and one hidden and never read with no model, which the export says it left out. A selection stands
/// at the origin, what stands in it placed about it; its own visibility is not the file's.
std::vector<io::ExportProp> exportedProps(const doc::Scene& scene, ExportScope scope, uint32_t selected);

/// File › Export glTF (the old app's Export dialog's Model tab): the selected prop and what stands in
/// it, or the whole scene, as a binary glTF (io::exportGlb) as it looks now, with its skeleton so it can
/// be posed further elsewhere. The dialog says what it would write; the file is written on a thread of
/// the exporter's own from the document's version as it was asked for, so the window carries on, and
/// what came of it is said in the status bar, its notes in a message box.
class ModelExporter final : public QObject {
  Q_OBJECT

public:
  /// Exports `session`'s document, telling `window`, which it is a child of; a whole scene's with its
  /// view as a camera, of the shape `viewAspect` gives (width over height)
  ModelExporter(QMainWindow& window, session::Session& session, std::function<float()> viewAspect);
  ~ModelExporter() override;

  /// Shows what an export would write and asks what to export and where, then exports it there
  void exportDialog();
  /// Writes `scope` of the document's `version` (none: the version as it is now) to `path`, on the
  /// exporter's thread; `selected` is the selection's prop (doc::Prop::id) a Selection exports
  void exportTo(const QString& path, ExportScope scope, uint32_t selected = 0, std::shared_ptr<const doc::Scene> version = {});
  /// From now on what comes of an export goes to the log, never to a dialog (an unattended run's)
  void setUnattended(bool unattended) { m_unattended = unattended; }

signals:
  /// An export has ended, said already: the file written, or not
  void finished(bool written);

private:
  /// Tells the window, or the log, what came of an export to `path` that took `seconds`
  void report(const QString& path, const io::ExportResult& result, double seconds);

  QMainWindow&           m_window;
  session::Session&      m_session;
  std::function<float()> m_viewAspect;
  bool                   m_unattended = false;
  std::stop_source       m_stop;    // an export under way stops as the window closes
  core::Worker           m_writer;  // last, so it stops first
};

}  // namespace fv::app
