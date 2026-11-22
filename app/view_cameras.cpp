#include "app/view_cameras.hpp"

#include "engine/session/session.hpp"

#include <QAction>
#include <QActionGroup>
#include <QMenu>
#include <QSettings>

#include <algorithm>
#include <vector>

namespace fv::app {

namespace {
// whether the markers show (QSettings)
constexpr char kMarkersKey[] = "view/markers";

// The scene's cameras, in its order
std::vector<const doc::Prop*> camerasOf(const session::Session& session) {
  std::vector<const doc::Prop*> cameras;
  for(const doc::Prop& prop : session.document().scene->props)
    if(prop.camera)
      cameras.push_back(&prop);
  return cameras;
}
}  // namespace

bool markersShown() {
  return QSettings().value(kMarkersKey, true).toBool();
}

void addCameraActions(QMenu* view, session::Session& session, std::function<void(const QString&)> say) {
  view->addSeparator();
  QMenu* through = view->addMenu(QObject::tr("Look &through"));
  // made each time it opens: the scene's cameras, the one looked through checked
  QObject::connect(through, &QMenu::aboutToShow, through, [through, &session] {
    through->clear();
    auto*      group = new QActionGroup(through);
    const auto add   = [&](const QString& label, uint32_t id) {
      QAction* action = through->addAction(label, through, [&session, id] { session.lookThrough(id); });
      action->setCheckable(true);
      action->setChecked(session.viewCamera() == id);
      group->addAction(action);
    };
    add(QObject::tr("Perspective (free view)"), 0);
    for(const doc::Prop* camera : camerasOf(session))
      add(QString::fromStdString(camera->name), camera->id);
  });
  view->addAction(QObject::tr("&Next camera"), QKeySequence(Qt::Key_0), view, [&session, say] {
    const std::vector<const doc::Prop*> cameras = camerasOf(session);
    if(cameras.empty()) {
      say(QObject::tr("There are no cameras in the scene: add one with Camera from view."));
      return;
    }
    // the cameras in turn, then the free view again
    const auto at = std::ranges::find(cameras, session.viewCamera(), &doc::Prop::id);
    session.lookThrough(at == cameras.end() ? cameras.front()->id : at + 1 == cameras.end() ? 0 : (*(at + 1))->id);
  });
  QAction* free = view->addAction(QObject::tr("Back to the &free view"), QKeySequence(Qt::KeypadModifier | Qt::Key_5),
                                  view, [&session] { session.lookThrough(0); });
  // never disabled: a menu shown in the free view would leave its key dead once a camera is looked through
  free->setToolTip(QObject::tr("Leave the camera looked through for the free view, where it was left (Numpad 5)"));
  view->addAction(QObject::tr("&Camera from view"), view, [&session] { session.addCamera(); })
      ->setToolTip(QObject::tr("A camera where the view is now, to come back to it or render from it"));
  QAction* locked = view->addAction(QObject::tr("Loc&ked"));
  locked->setCheckable(true);
  locked->setToolTip(QObject::tr("Orbiting, panning and zooming while looking through a locked camera don't move it"));
  QObject::connect(locked, &QAction::triggered, view, [&session](bool on) {
    const doc::Prop* prop = session.document().scene->find(session.viewCamera());
    if(prop && prop->camera) {
      doc::PropCamera camera = *prop->camera;
      camera.locked          = on;
      session.setCamera(prop->id, camera);
    }
  });
  QObject::connect(view, &QMenu::aboutToShow, locked, [locked, &session] {
    const doc::Prop* prop = session.document().scene->find(session.viewCamera());
    locked->setEnabled(prop && prop->camera);
    locked->setChecked(prop && prop->camera && prop->camera->locked);
  });
  QAction* markers = view->addAction(QObject::tr("Camera and light &markers"));
  markers->setCheckable(true);
  markers->setToolTip(QObject::tr("Cameras and lights have no mesh: they show as line markers you can click"));
  markers->setChecked(markersShown());
  session.setMarkersShown(markersShown());
  QObject::connect(markers, &QAction::toggled, view, [&session](bool on) {
    QSettings().setValue(kMarkersKey, on);
    session.setMarkersShown(on);
  });
  view->setToolTipsVisible(true);
}

}  // namespace fv::app
