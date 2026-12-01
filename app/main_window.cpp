#include "app/main_window.hpp"

#include "app/animation_panel.hpp"
#include "app/command_palette.hpp"
#include "app/display_menu.hpp"
#include "app/folders.hpp"
#include "app/frame_sequence.hpp"
#include "app/image_render.hpp"
#include "app/image_saver.hpp"
#include "app/library_dock.hpp"
#include "app/material_panel.hpp"
#include "app/model_exporter.hpp"
#include "app/morphs_panel.hpp"
#include "app/notices.hpp"
#include "app/physics_panel.hpp"
#include "app/pose_panel.hpp"
#include "app/preferences.hpp"
#include "app/render_panel.hpp"
#include "app/scene_panel.hpp"
#include "app/sidebar.hpp"
#include "app/stage_panels.hpp"
#include "app/turntable.hpp"
#include "app/view_cameras.hpp"
#include "app/viewport_overlays.hpp"
#include "app/viewport_widget.hpp"
#include "app/walk_smoke.hpp"
#include "app/wardrobe_panel.hpp"
#include "app/world_panel.hpp"
#include "engine/daz/editable.hpp"
#include "engine/daz/pose.hpp"
#include "engine/io/pose_names.hpp"
#include "engine/render/device.hpp"
#include "engine/session/session.hpp"

#include <nvutils/logger.hpp>

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QLabel>
#include <QMenuBar>
#include <QPushButton>
#include <QSettings>
#include <QStatusBar>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

namespace fv::app {

namespace {
constexpr int    kStatusIntervalMs = 500;                      // how often the status bar reads the viewport's stats
constexpr auto   kStallTest        = std::chrono::seconds(5);  // Debug › Stall: as long as a cold shader build
constexpr QSize  kDefaultSize{1600, 900};
constexpr double kBusyAfterMs = 250;  // no frame for this long: the status bar says the render thread is busy

// The frames a view can be composed for, as the app offers them (src/lib/frame.ts): width over height
struct FrameShape {
  const char* label;
  float       aspect;
  const char* title;
};
constexpr FrameShape kFrameShapes[] = {
    {"16:9", 16.0f / 9.0f, "Widescreen video"},
    {"3:2", 3.0f / 2.0f, "A 35 mm still, landscape"},
    {"4:3", 4.0f / 3.0f, "Most compact and phone cameras, landscape"},
    {"1:1", 1.0f, "Square"},
    {"4:5", 4.0f / 5.0f, "A portrait post"},
    {"2:3", 2.0f / 3.0f, "A 35 mm still, portrait"},
    {"9:16", 9.0f / 16.0f, "A phone held upright: stories, reels"},
    {"2.39:1", 2.39f, "Cinema scope"},
};
constexpr float kNoFrame = 0.0f;  // the frame guide's aspect for none: the view's own shape
// A saved aspect this close to a listed one is that one (the app's frameLabel): a float's rounding
// on its way through the settings is far smaller, and the listed aspects lie much farther apart
constexpr float kSameAspect       = 1e-3f;
constexpr char  kFrameAspectKey[] = "view/frameAspect";  // the settings' key for the frame guide's aspect
constexpr char  kWindowStateKey[] = "window/state";      // the panels' places, and which show
constexpr char  kOpenFolderKey[]  = "open/folder";       // where a file was last opened from
constexpr char  kSaveFolderKey[]  = "save/folder";       // and where a scene was last saved
constexpr char  kSceneExtension[] = ".fvscene";
// Debug › Time an edit: how far it moves a prop up, metres (a centimetre: seen, and nothing in the
// scene goes through anything), and how often an unattended run looks whether a draw is done
constexpr float kTimingNudge  = 0.01f;
constexpr int   kTimingPollMs = 100;
// The undo step --material-preset sets on its figure's first surface, and undoes by its name
constexpr char kSmokeValueStep[] = "Roughness";
constexpr int  kLibraryWidth     = 560;  // px, the Library's before it is ever resized: four cards across
// How long a notice of the session's (what a shape preset did, what an open left out) stays: a sentence's
// reading, and a moment more (the old app's notices of them)
constexpr auto kSessionNote = std::chrono::seconds(6);
// --cameras: how far it drags the view, pixels (a fifth of a turn); the light mix it sets, the lamps a
// stop up and the sky a warm tint; and the steps it undoes after: the light put back as it starts, the free
// view, the lock, the mix, the move, the look through, the light and the camera
constexpr float     kCameraSmokeOrbit = 240.0f;
constexpr float     kCameraSmokeStops = 1.0f;
constexpr glm::vec3 kCameraSmokeTint  = glm::vec3(1.0f, 0.8f, 0.6f);
constexpr int       kCameraSmokeSteps = 8;

// The frame guide's aspect as last chosen (View › Frame guide); none until one is
float savedFrameAspect() {
  return QSettings().value(kFrameAspectKey, kNoFrame).toFloat();
}

}  // namespace

MainWindow::MainWindow(render::Device& device)
    : m_device(device) {
  setWindowTitle(QApplication::applicationName());
  m_viewport = new ViewportWidget(device, this);
  setCentralWidget(m_viewport);
  // what the session's loader and the viewport hand back runs here, on the UI thread: queued on this
  // window, so it is dropped with it
  m_session = std::make_unique<session::Session>(*m_viewport, [this](std::function<void()> job) {
    QMetaObject::invokeMethod(this, std::move(job), Qt::QueuedConnection);
  });
  m_viewport->setSession(m_session.get());
  m_session->setContentLibrary(contentLibrary(), contentCache());
  m_session->setLoading(savedLoading());
  m_notices    = new Notices(*this, *m_viewport);
  m_sidebar    = new Sidebar(this);
  m_scenePanel = new ScenePanel(*m_session, [this] { showLibrary(); });
  m_renderPanel =
      new RenderPanel([this](const render::RenderSettings& settings) { m_viewport->viewport().setSettings(settings); });
  m_lightPanel  = new LightPanel(*m_session);
  m_worldPanel  = new WorldPanel(*m_session, [this](const QString& said) { m_notices->notify(said); });
  m_cameraPanel = new CameraPanel(*m_session, [this] { return m_viewport->viewport().stats().cloudReading; });
  m_materialPanel =
      new MaterialPanel(*m_session, [this](const QString& text) { m_library->showMaterials(text); }, contentLibrary());
  m_morphsPanel = new MorphsPanel(*m_session);
  m_posePanel   = new PosePanel(*m_session);
  // what a figure wears: put on from the Library; a surface's values in the Material tab
  m_wardrobePanel = new WardrobePanel(
      *m_session, contentLibrary(), [this] { showLibrary(); },
      [this](uint32_t prop, uint32_t material, std::vector<uint32_t> group, std::string groupName) {
        m_session->setSelected(prop);
        m_sidebar->showTab("material");
        m_materialPanel->pick(material, std::move(group), std::move(groupName));
      });
  m_animationPanel = new AnimationPanel(*m_session, [this] { m_frameSequence->dialog(); }, [this] { toggleWalk(); });
  m_physicsPanel   = new PhysicsPanel(*m_session, [this] { return m_morphsPanel->figure(); });
  m_sidebar->addTab("scene", tr("Scene"), tr("What is in the scene, and where each prop stands"), m_scenePanel);
  m_sidebar->addTab("morphs", tr("Morphs"),
                    tr("The selected DAZ figure's dials: its shape, its face, its expressions and the rest"), m_morphsPanel);
  m_sidebar->addTab("pose", tr("Pose"),
                    tr("The selected DAZ figure's bones: pick one in the list or on the figure, and turn it by its "
                       "sliders or the gizmo"),
                    m_posePanel);
  m_sidebar->addTab("wardrobe", tr("Wardrobe"),
                    tr("What the DAZ figure wears: put on from the Library, shown or hidden, its colour, fit, maps, tiling "
                       "and fabric"),
                    m_wardrobePanel);
  m_sidebar->addTab("physics", tr("Physics"),
                    tr("What happens to the DAZ figure by itself: rain on its skin, its drops running down as it is posed"),
                    m_physicsPanel);
  m_session->setSkinRainListener([this] { m_physicsPanel->refresh(); });
  m_sidebar->addTab("animation", tr("Animation"),
                    tr("What moves in the scene: a model's clips, a DAZ animation on a figure, your keys; play and scrub "
                       "them, and save their frames"),
                    m_animationPanel);
  m_session->setAnimationListener([this] { m_animationPanel->showTime(); });
  m_session->setWalkListener([this] { walkChanged(); });
  // a click in the view picks a bone, and the gizmo is drawn, while the Pose tab shows; the Wardrobe tab
  // lists a row's colours from the Library's index, which is read once it shows
  m_sidebar->setTabListener([this](const QString& tab) {
    m_posePanel->setShown(tab == "pose");
    if(tab == "wardrobe" && m_library)
      m_library->requestIndex();
  });
  m_sidebar->addTab("light", tr("Light"),
                    tr("What lights the scene: the environment, the sun, the background and ground"), m_lightPanel);
  m_sidebar->addTab("world", tr("World"),
                    tr("What stands round the scene out to the horizon: a small planet under it, its sea, its bodies, its "
                       "map"),
                    m_worldPanel);
  m_session->setPlanetListener([this] { m_worldPanel->planetChanged(); });
  m_worldPanel->setGrassShadows([this] { return m_renderPanel->settings().grassShadows; },
                                [this](bool on) { m_renderPanel->setGrassShadows(on); });
  m_sidebar->addTab("camera", tr("Camera"), tr("The lens, and the exposure the picture is developed with"), m_cameraPanel);
  m_sidebar->addTab("material", tr("Material"),
                    tr("The selected figure's or prop's surfaces: click one in the viewport to pick it"), m_materialPanel);
  m_sidebar->addTab("render", tr("Render"), tr("How the renderer draws: the moving view, the still, the display"), m_renderPanel);
  // a scene file sets the light, the look and the view: the tabs show them
  m_session->setStageListener([this] {
    m_lightPanel->refresh();
    m_worldPanel->refresh();
    m_cameraPanel->refresh();
  });
  m_session->setDocumentListener([this] { documentChanged(); });
  // a lighting step: its history, and the tabs that show the light (each other panel stays as it is)
  m_session->setLightListener([this] {
    historyChanged();
    m_lightPanel->refresh();
    m_cameraPanel->refresh();
  });
  // a click in the view selects: the status bar names it, and the log; the status once the session is
  // done, as it may say so in the middle of an edit, and the status may show a dialog
  m_session->setSelectionListener([this] {
    const QString name = selectionName();
    LOGI("Selection: %s\n", name.isEmpty() ? "none" : name.toStdString().c_str());
    QMetaObject::invokeMethod(this, &MainWindow::updateStatus, Qt::QueuedConnection);
  });
  addDockWidget(Qt::RightDockWidgetArea, m_sidebar);
  m_library = new LibraryDock(this, [this](const std::string& file, library::Kind kind, bool alone) {
    // a shape preset goes on the figure the Morphs tab edits: the one selected, else the last, else
    // the only one
    if(kind == library::Kind::Shape) {
      m_session->applyShapePreset(m_morphsPanel->figure(), file);
      updateStatus();
      return;
    }
    // a pose on the figure the Pose tab edits, by the same rule
    if(kind == library::Kind::Pose) {
      m_session->applyPosePreset(m_posePanel->figure(), file);
      updateStatus();
      return;
    }
    // clothing, shoes and hair on it too: on, or off when it wears it already; with Shift, a prop of its own
    if((kind == library::Kind::Wardrobe || kind == library::Kind::Hair) && !alone) {
      // a 3Delight-era item takes its product's installed Iray material that keeps its look
      m_session->putOn(m_morphsPanel->figure() != 0 ? m_morphsPanel->figure() : m_wardrobePanel->figure(), file, {},
                       m_wardrobePanel->irayCandidates(file));
      updateStatus();
      return;
    }
    // what a scene file names it: a figure a character, a set a set, anything else a DAZ prop
    addDazAsset(QString::fromStdString(file), kind == library::Kind::Figure ? "character" :
                                              kind == library::Kind::Set    ? "set" :
                                                                              "prop");
  });
  m_library->setLibrary(contentLibrary(), contentCache());
  // a material preset of a piece's product is that piece's colour (the old Library's swatches), on the
  // figure selected, else the one the Wardrobe shows; else it goes on as the Material tab puts one on
  m_library->setPutOn([this](const library::File& file) {
    const doc::Prop* selected = m_session->document().scene->find(m_session->selected());
    const uint32_t   figure   = selected && selected->figure ? selected->id : m_wardrobePanel->figure();
    if(const QString said = m_wardrobePanel->putOnAsColour(file, figure,
                                                           [this, path = file.path, type = file.type] {
                                                             m_library->showNote(m_materialPanel->putOn(path, type));
                                                           });
       !said.isEmpty())
      return said;
    return m_materialPanel->putOn(file.path, file.type);
  });
  m_library->setWornCheck([this](const std::string& file) {
    const uint32_t figure = m_morphsPanel->figure() != 0 ? m_morphsPanel->figure() : m_wardrobePanel->figure();
    return !m_session->itemsFrom(figure, file).empty();
  });
  m_library->setIndexListener(
      [this](std::shared_ptr<const library::Index> index) { m_wardrobePanel->setIndex(std::move(index)); });
  addDockWidget(Qt::LeftDockWidgetArea, m_library);
  resizeDocks({m_library}, {kLibraryWidth}, Qt::Horizontal);
  m_imageSaver    = new ImageSaver(*this, m_viewport->viewport());
  m_modelExporter = new ModelExporter(*this, *m_session, [this] {
    return m_viewport->height() > 0 ? float(m_viewport->width()) / float(m_viewport->height()) : 1.0f;
  });
  m_overlays      = new ViewportOverlays(*this, *m_viewport, *m_session, device);
  m_displayMenu =
      new DisplayMenu(*this, *m_viewport, *m_session, device, *m_overlays, [this] { return m_renderPanel->settings(); });
  m_turntable     = new Turntable(*this, *m_session, m_viewport->viewport());
  m_frameSequence = new FrameSequence(*this, *m_session, m_viewport->viewport());
  m_imageRender   = new ImageRender(*this, *m_session, m_viewport->viewport(), device, *m_turntable, *m_frameSequence,
                                    {.frameAspect = [] { return savedFrameAspect(); },
                                     .settings    = [this] { return m_renderPanel->settings(); },
                                     .shows =
                                         [this] {
                                         // the selected prop, else the document
                                         const doc::Prop* prop = m_session->document().scene->find(m_session->selected());
                                         return QString::fromStdString(prop ? prop->name : m_session->documentName());
                                         }});
  m_notices->setTakenBelow([this] { return m_overlays->takenBelow(); });
  m_palette = new CommandPalette(this, [this] {
    std::vector<PaletteCommand> commands = menuCommands(*menuBar());
    // and every sidebar tab, shown as a click on it shows it
    for(const Sidebar::Tab& tab : m_sidebar->tabs())
      commands.push_back(
          {.text = {.label = tr("%1 tab").arg(tab.label), .group = tr("Panels"), .keywords = tr("go to panel %1").arg(tab.tip)},
           .run = [this, id = tab.id] { m_sidebar->openTab(id); }});
    return commands;
  });
  buildMenus();
  documentChanged();

  m_status = new QLabel(this);
  statusBar()->addWidget(m_status);
  connect(&m_statusTimer, &QTimer::timeout, this, &MainWindow::updateStatus);
  m_statusTimer.start(kStatusIntervalMs);

  QSettings settings;
  if(!restoreGeometry(settings.value("window/geometry").toByteArray()))
    resize(kDefaultSize);
  restoreState(settings.value(kWindowStateKey).toByteArray());
  m_sidebar->restore();
}

MainWindow::~MainWindow() {
  m_session->stop();
  m_viewport->setSession(nullptr);
  m_viewport->stop();
}

QString MainWindow::startViewport() {
  // before the render thread starts: its first frame draws with them
  m_viewport->viewport().setSettings(m_renderPanel->settings());
  const QString error = m_viewport->start();
  m_session->setFraming({.aspect = savedFrameAspect()});
  m_session->show();
  updateStatus();
  return error;
}

void MainWindow::closeEvent(QCloseEvent* event) {
  if(!settleChanges()) {
    event->ignore();
    return;
  }
  QSettings settings;
  settings.setValue("window/geometry", saveGeometry());
  if(!m_unattended)  // whose panel is hidden for the run
    settings.setValue(kWindowStateKey, saveState());
  m_statusTimer.stop();
  m_session->stop();
  m_viewport->stop();  // before the native window goes
  event->accept();
}

void MainWindow::buildMenus() {
  QMenu* file = menuBar()->addMenu(tr("&File"));
  file->addAction(tr("&New"), QKeySequence::New, this, &MainWindow::newDocument);
  file->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::openDialog);
  file->addAction(tr("&Save"), QKeySequence::Save, this, &MainWindow::save);
  // Windows has no key of its own for Save As
  file->addAction(tr("Save &As..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_S), this, &MainWindow::saveAs);
  file->addSeparator();
  file->addAction(tr("Save &Image..."), QKeySequence(Qt::CTRL | Qt::Key_E), m_imageSaver, &ImageSaver::saveDialog);
  file->addAction(tr("&Render Image..."), QKeySequence(Qt::CTRL | Qt::Key_R), m_imageRender, &ImageRender::dialog)
      ->setToolTip(tr("The picture at any size, refined to its still and saved: one image, a turntable or the animation's frames"));
  file->addAction(tr("Save &Turntable..."), m_turntable, &Turntable::dialog);
  file->addAction(tr("Save A&nimation Frames..."), m_frameSequence, &FrameSequence::dialog);
  file->addAction(tr("E&xport glTF..."), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E), m_modelExporter, &ModelExporter::exportDialog);
  file->addSeparator();
  file->addAction(tr("Pr&eferences..."), QKeySequence(Qt::CTRL | Qt::Key_Comma), this, &MainWindow::preferences)
      ->setToolTip(tr("The content library's folders, how its assets load, the cache, the interface's size"));
  file->addSeparator();
  file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

  buildEditMenu(menuBar()->addMenu(tr("&Edit")));

  QMenu* view = menuBar()->addMenu(tr("&View"));
  // the selection, else everything (the old app's F); everything (Shift+F)
  view->addAction(tr("&Frame the selection, or everything"), QKeySequence(Qt::Key_F), this, [this] { frameChosen(); });
  view->addAction(tr("Frame &all"), QKeySequence(Qt::SHIFT | Qt::Key_F), this, [this] { m_session->frameScene(); });
  m_walk = view->addAction(tr("&Walk the figure"), QKeySequence(Qt::CTRL | Qt::Key_G), this, [this] { toggleWalk(); });
  m_walk->setCheckable(true);
  m_walk->setToolTip(
      tr("Walk the selected DAZ figure around the scene as a game's character, the view following it: W A S D or the "
         "arrows to walk, Shift to run, drag to look around, Esc to stop. Where it went is one undo step."));
  buildFrameMenu(view->addMenu(tr("F&rame guide")));
  m_displayMenu->addToMenu(view);
  m_overlays->addToMenu(view);
  addCameraActions(view, *m_session,
                   [this](const QString& said) { m_notices->notify(said, NoticeKind::Info, kSessionNote); });
  view->addSeparator();
  QAction* sidebar = m_sidebar->toggleViewAction();
  sidebar->setText(tr("&Sidebar"));
  view->addAction(sidebar);
  QAction* library = m_library->toggleViewAction();
  library->setText(tr("&Library"));
  library->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_L));
  view->addAction(library);

  QMenu* debug = menuBar()->addMenu(tr("&Debug"));
  debug->addAction(tr("&Stall the render thread for %1 s").arg(kStallTest.count()), this,
                   [this] { m_viewport->viewport().stall(kStallTest); });
  debug->addAction(tr("&Time an edit"), this, [this] { timeEdit(); });

  QMenu*   help     = menuBar()->addMenu(tr("&Help"));
  QAction* commands = help->addAction(tr("&Commands and Keyboard Shortcuts..."), this, &MainWindow::showCommands);
  commands->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_K), QKeySequence(Qt::Key_F1), QKeySequence(Qt::Key_Question)});
  commands->setToolTip(tr("Every menu action and sidebar tab by name, found by typing a few letters of it"));
}

void MainWindow::showCommands() {
  m_palette->open();
}

void MainWindow::preferences() {
  PreferencesDialog dialog(
      *this, {.libraryChanged = [this] { libraryChanged(); },
              .loadingChanged = [this](const session::Session::Loading& loading) { m_session->setLoading(loading); },
              .browseLibrary  = [this] { showLibrary(); }});
  dialog.exec();
}

void MainWindow::libraryChanged() {
  m_session->setContentLibrary(contentLibrary(), contentCache());
  m_library->setLibrary(contentLibrary(), contentCache());
  m_materialPanel->setLibraries(contentLibrary());
  m_wardrobePanel->setLibraries(contentLibrary());
}

void MainWindow::buildEditMenu(QMenu* menu) {
  m_undo = menu->addAction(tr("&Undo"), QKeySequence::Undo, this, [this] { m_session->undo(); });
  m_redo = menu->addAction(tr("&Redo"), this, [this] { m_session->redo(); });
  m_redo->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Y), QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z)});
  m_scenePanel->addToEditMenu(menu);
}

void MainWindow::frameChosen() {
  const std::vector<uint32_t> chosen = m_scenePanel->chosen();
  if(chosen.empty())
    m_session->frameScene();
  else
    m_session->frameProps(chosen);
}

void MainWindow::toggleWalk() {
  if(m_session->walking() != 0)
    m_session->stopWalking();
  else
    m_session->startWalking(m_animationPanel->figure());
  m_walk->setChecked(m_session->walking() != 0);  // a walk that couldn't start leaves it unchecked
}

void MainWindow::walkChanged() {
  m_viewport->walkingChanged();
  m_walk->setChecked(m_session->walking() != 0);
  m_animationPanel->refresh();
}

void MainWindow::walkWhenDrawn() {
  new WalkSmoke(*m_session, this);
}

void MainWindow::newDocument() {
  // everything out of the scene, an undo step: asked first, as the old app asked
  if(!m_unattended && !m_session->document().scene->props.empty()) {
    const QString unsaved = m_session->modified() ? tr(" It has changes that weren't saved.") : QString();
    QMessageBox   ask(QMessageBox::Warning, tr("New scene"), tr("Remove everything from the scene?%1").arg(unsaved),
                      QMessageBox::Cancel, this);
    QPushButton*  clear = ask.addButton(tr("Clear"), QMessageBox::AcceptRole);
    ask.setDefaultButton(clear);
    ask.exec();
    if(ask.clickedButton() != clear)
      return;
  }
  m_session->newDocument();
  updateStatus();
}

void MainWindow::documentChanged() {
  const std::string name = m_session->documentName();
  setWindowTitle(name.empty() ? QApplication::applicationName() :
                                tr("%1[*] - %2").arg(QString::fromStdString(name), QApplication::applicationName()));
  historyChanged();
  m_scenePanel->refresh();
  m_lightPanel->refresh();   // its lights
  m_cameraPanel->refresh();  // its cameras, and the lens of the one looked through
  m_materialPanel->refresh();
  if(m_morphsPanel)
    m_morphsPanel->refresh();
  if(m_posePanel)
    m_posePanel->refresh();
  if(m_wardrobePanel)
    m_wardrobePanel->refresh();
  if(m_physicsPanel)
    m_physicsPanel->refresh();
  if(m_library)
    m_library->refreshSelection();  // Put on figure, or Take off once it is worn
  if(m_animationPanel)
    m_animationPanel->refresh();
}

void MainWindow::historyChanged() {
  setWindowModified(m_session->modified());
  if(!m_undo)
    return;
  const doc::History& history = m_session->history();
  m_undo->setEnabled(history.canUndo());
  m_undo->setText(history.canUndo() ? tr("&Undo %1").arg(QString::fromStdString(history.undoLabel())) : tr("&Undo"));
  m_redo->setEnabled(history.canRedo());
  m_redo->setText(history.canRedo() ? tr("&Redo %1").arg(QString::fromStdString(history.redoLabel())) : tr("&Redo"));
}

bool MainWindow::save() {
  const std::filesystem::path& path = m_session->scenePath();
  if(path.empty())
    return saveAs();
  if(const std::string error = m_session->save(path); !error.empty()) {
    m_notices->notify(tr("The scene couldn't be saved: %1").arg(QString::fromStdString(error)), NoticeKind::Error);
    return false;
  }
  return true;
}

bool MainWindow::saveAs() {
  // its scene file; else beside the glTF it came from, named as it is; else where the last was saved
  QSettings             settings;
  std::filesystem::path start = m_session->scenePath();
  if(start.empty() && !m_session->openedPath().empty())
    start = std::filesystem::path(m_session->openedPath()).replace_extension(kSceneExtension);
  QString chosen = QFileDialog::getSaveFileName(this, tr("Save scene"),
                                                start.empty() ? settings.value(kSaveFolderKey).toString() :
                                                                QString::fromStdWString(start.wstring()),
                                                tr("Figure Viewer scenes (*.fvscene)"));
  if(chosen.isEmpty())
    return false;
  if(!chosen.endsWith(QString::fromLatin1(kSceneExtension), Qt::CaseInsensitive))
    chosen += QString::fromLatin1(kSceneExtension);
  settings.setValue(kSaveFolderKey, QFileInfo(chosen).absolutePath());
  if(const std::string error = m_session->save(std::filesystem::path(chosen.toStdWString())); !error.empty()) {
    m_notices->notify(tr("The scene couldn't be saved: %1").arg(QString::fromStdString(error)), NoticeKind::Error);
    return false;
  }
  return true;
}

bool MainWindow::settleChanges() {
  if(m_unattended || !m_session->modified())
    return true;
  const QString name = QString::fromStdString(m_session->documentName());
  const auto answer = QMessageBox::warning(this, QApplication::applicationName(),
                                           tr("%1 has changes that aren't saved. Save them?").arg(name),
                                           QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
  if(answer == QMessageBox::Save)
    return save();
  return answer == QMessageBox::Discard;
}

bool MainWindow::timeEdit() {
  const doc::Scene& scene = *m_session->document().scene;
  const doc::Prop*  prop  = scene.find(m_session->selected());
  for(size_t i = 0; !prop && i < scene.props.size(); ++i)
    if(scene.props[i].model && doc::drawn(scene, scene.props[i]))
      prop = &scene.props[i];
  if(!prop)
    return false;
  scene::Transform placement = prop->placement;
  placement.translation.y += kTimingNudge;
  LOGI("Timing an edit: %s moved up\n", prop->name.c_str());
  m_session->setPlacement(prop->id, placement);
  return true;
}

void MainWindow::timeEditOnceDrawn() {
  m_timingStep = 0;
  connect(&m_timingTimer, &QTimer::timeout, this, [this] {
    if(m_session->sceneInfo().loading)
      return;  // the scene, or the edit, is still on its way
    switch(m_timingStep++) {
      case 0:
        if(!timeEdit()) {
          LOGE("Timing an edit: there is no prop to move\n");
          close();
        }
        break;
      case 1:
        LOGI("Timing an edit: %s\n", m_session->history().undoLabel().c_str());
        m_session->undo();
        break;
      default:
        m_timingTimer.stop();
        close();
    }
  });
  m_timingTimer.start(kTimingPollMs);
}

void MainWindow::putMaterialPresetWhenDrawn(const QString& file) {
  auto* timer = new QTimer(this);
  auto  step  = std::make_shared<int>(0);
  connect(timer, &QTimer::timeout, this, [this, timer, step, file = file.toStdString()] {
    const session::Session::SceneInfo& scene = m_session->sceneInfo();
    if(scene.loading || scene.triangles == 0)
      return;  // the scene, or what was done to it, is still on its way
    // after the run's dial and pose (--dial, --pose), set and drawn: they make steps of their own, on the
    // same figure, so each step below is the newest, and the undo takes back its own value
    if(m_dialWhenDrawn || m_poseWhenDrawn)
      return;
    const doc::Scene& document = *m_session->document().scene;
    const auto        figure   = std::ranges::find_if(document.props, [](const doc::Prop& prop) {
      return prop.kind == doc::Prop::Kind::Daz && prop.model && !prop.model->materials.empty();
    });
    if(figure == document.props.end()) {
      LOGE("Material preset: the scene has no DAZ figure to put %s on\n", file.c_str());
      timer->stop();
      return;
    }
    const uint32_t id = figure->id;
    if(m_session->restyling(id))
      return;
    const auto& history = m_session->history();
    switch((*step)++) {
      case 0:
        m_session->setSelected(id);  // the Material tab shows it
        m_session->applyMaterialPreset(id, file);
        break;
      case 1:
        LOGI("Material preset: %s on %s, %zu materials\n", history.undoLabel().c_str(), figure->name.c_str(),
             doc::materialsOf(*figure).size());
        if(const std::string error =
               m_session->setMaterialValues(id, {0}, {{std::string(scene::edit::kRoughness), scene::EditValue(0.35f)}}, kSmokeValueStep);
           !error.empty())
          LOGE("Material value: %s\n", error.c_str());
        break;
      case 2:
        if(history.undoLabel() != kSmokeValueStep) {
          LOGE("Material value: the newest step is %s, not its own\n", history.undoLabel().c_str());
          break;
        }
        LOGI("Material value: %s, undone\n", history.undoLabel().c_str());
        m_session->undo();
        break;
      default:
        timer->stop();
        timer->deleteLater();
    }
  });
  timer->start(kTimingPollMs);
}

void MainWindow::wearWhenDrawn(const QString& file) {
  auto* timer = new QTimer(this);
  auto  step  = std::make_shared<int>(0);
  auto  keys  = std::make_shared<std::vector<std::string>>();
  auto  since = std::make_shared<std::chrono::steady_clock::time_point>();
  connect(timer, &QTimer::timeout, this, [this, timer, step, keys, since, file = file.toStdString()] {
    const session::Session::SceneInfo& scene = m_session->sceneInfo();
    if(scene.loading || scene.triangles == 0)
      return;  // the scene, or what was put on or taken off, is still on its way
    // after the run's dial and pose (--dial, --pose), set and drawn: they make steps of their own
    if(m_dialWhenDrawn || m_poseWhenDrawn)
      return;
    const doc::Scene& document = *m_session->document().scene;
    const auto figure = std::ranges::find_if(document.props, [](const doc::Prop& prop) { return prop.figure != nullptr; });
    if(figure == document.props.end()) {
      LOGE("Wardrobe: the scene has no DAZ figure to put %s on\n", file.c_str());
      timer->stop();
      return;
    }
    const uint32_t id = figure->id;
    if(m_session->dressing(id) || m_session->restyling(id))
      return;
    const auto& history = m_session->history();
    const auto  ms      = [&] {
      return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - *since).count();
    };
    switch((*step)++) {
      case 0:
        m_session->setSelected(id);  // the Wardrobe tab shows it
        m_sidebar->showTab("wardrobe");
        *since = std::chrono::steady_clock::now();
        m_session->putOn(id, file);
        break;
      case 1:
        *keys = m_session->itemsFrom(id, file);
        if(keys->empty()) {
          LOGE("Wardrobe: %s didn't go on %s\n", file.c_str(), figure->name.c_str());
          *step = -1;
          break;
        }
        LOGI("Wardrobe: %s, %zu items, %zu vertex sets, %zu materials, put on and drawn in %.0f ms\n",
             history.undoLabel().c_str(), keys->size(), figure->model->vertices.size(), figure->model->materials.size(), ms());
        m_session->setItemsShown(id, *keys, false);
        break;
      case 2:
        LOGI("Wardrobe: %s, %zu of its items hidden\n", history.undoLabel().c_str(), figure->hiddenItems.size());
        m_session->undo();
        break;
      case 3:
        if(!figure->hiddenItems.empty())
          LOGE("Wardrobe: the hiding wasn't undone\n");
        *since = std::chrono::steady_clock::now();
        m_session->takeOffItems(id, *keys);
        break;
      case 4:
        if(!m_session->itemsFrom(id, file).empty())
          LOGE("Wardrobe: %s didn't come off\n", file.c_str());
        LOGI("Wardrobe: %s, taken off and drawn in %.0f ms; undone\n", history.undoLabel().c_str(), ms());
        m_session->undo();
        break;
      case 5:
        if(m_session->itemsFrom(id, file).empty())
          LOGE("Wardrobe: undoing the take-off didn't put %s back on\n", file.c_str());
        [[fallthrough]];
      default:
        timer->stop();
        timer->deleteLater();
    }
  });
  timer->start(kTimingPollMs);
}

void MainWindow::camerasWhenDrawn() {
  auto* timer  = new QTimer(this);
  auto  step   = std::make_shared<int>(0);
  auto  camera = std::make_shared<uint32_t>(0);
  connect(timer, &QTimer::timeout, this, [this, timer, step, camera] {
    const session::Session::SceneInfo& scene = m_session->sceneInfo();
    if(scene.loading || scene.triangles == 0)
      return;  // the scene, or what was done to it, is still on its way
    // after the run's dial and pose (--dial, --pose), set and drawn: they make steps of their own
    if(m_dialWhenDrawn || m_poseWhenDrawn)
      return;
    const auto& history = m_session->history();
    const auto  where   = [this, camera] {
      const doc::Scene& document = *m_session->document().scene;
      const doc::Prop*  prop     = document.find(*camera);
      return prop ? glm::vec3(doc::toWorld(document, *prop)[3]) : glm::vec3(0.0f);
    };
    using Group = scene::LightMix::Group;
    switch((*step)++) {
      case 0: {
        *camera = m_session->addCamera();
        m_session->addLight(scene::Light::Type::Spot);
        LOGI("Cameras: %s\n", history.undoLabel().c_str());
        // looking through it, the view's drag moves it once it ends
        m_session->lookThrough(*camera);
        LOGI("Cameras: %s\n", history.undoLabel().c_str());
        const glm::vec3 before = where();
        m_session->orbit(kCameraSmokeOrbit, 0.0f);
        if(where() != before)
          LOGE("Cameras: the camera looked through moved before the drag ended\n");
        m_session->endViewGesture();
        const float moved = glm::distance(where(), before);
        if(moved > 0.0f)
          LOGI("Cameras: %s: the camera looked through moved %.2f m with the view\n", history.undoLabel().c_str(), double(moved));
        else
          LOGE("Cameras: the camera looked through didn't move with the view\n");
        // the light mix: the lamps a stop up, the sky tinted
        scene::Surroundings mixed     = m_session->document().stage.surroundings;
        mixed.mix[Group::Lamps].stops = kCameraSmokeStops;
        mixed.mix[Group::Sky].tint    = kCameraSmokeTint;
        m_session->setSurroundings(mixed);
        break;
      }
      case 1: {
        // locked, it holds the view still; then back to the free view, both markers drawn
        doc::PropCamera locked = *m_session->document().scene->find(*camera)->camera;
        locked.locked          = true;
        m_session->setCamera(*camera, locked);
        const glm::vec3 before = where();
        m_session->orbit(kCameraSmokeOrbit, 0.0f);
        m_session->endViewGesture();
        if(where() != before)
          LOGE("Cameras: the locked camera moved with the view\n");
        else
          LOGI("Cameras: %s: the view held still\n", history.undoLabel().c_str());
        m_session->lookThrough(0);
        break;
      }
      case 2: {
        m_session->setSurroundings({});
        // the light as it starts, the free view, the lock, the mix, the move, the look through, the light
        // and the camera taken back (the light round the scene is an undo step too)
        for(int i = 0; i < kCameraSmokeSteps && history.canUndo(); ++i) {
          LOGI("Cameras: undo %s\n", history.undoLabel().c_str());
          m_session->undo();
        }
        if(m_session->document().scene->find(*camera))
          LOGE("Cameras: undoing didn't take the camera away\n");
        break;
      }
      default:
        timer->stop();
        timer->deleteLater();
    }
  });
  timer->start(kTimingPollMs);
}

void MainWindow::exportWhenDrawn(const QString& path) {
  auto* timer = new QTimer(this);
  connect(timer, &QTimer::timeout, this, [this, timer, path] {
    const session::Session::SceneInfo& scene = m_session->sceneInfo();
    if(scene.loading || scene.triangles == 0)
      return;  // the scene is still on its way
    timer->stop();
    timer->deleteLater();
    m_modelExporter->exportTo(path, ExportScope::Scene);
  });
  timer->start(kTimingPollMs);
}

void MainWindow::buildFrameMenu(QMenu* menu) {
  const float saved = savedFrameAspect();
  auto*       group = new QActionGroup(menu);
  auto        add   = [&](const QString& label, float aspect, const QString& title) {
    QAction* action = menu->addAction(label);
    action->setToolTip(title);
    action->setCheckable(true);
    action->setChecked(std::abs(aspect - saved) < kSameAspect);
    group->addAction(action);
    connect(action, &QAction::triggered, this, [this, aspect] {
      QSettings().setValue(kFrameAspectKey, aspect);
      m_session->setFraming({.aspect = aspect});
    });
  };
  add(tr("None"), kNoFrame, tr("The view's own shape"));
  menu->addSeparator();
  for(const FrameShape& shape : kFrameShapes)
    add(QString::fromUtf8(shape.label), shape.aspect, tr(shape.title));
  menu->setToolTipsVisible(true);
}

void MainWindow::open(const QString& path) {
  m_session->open(std::filesystem::path(path.toStdWString()));
  updateStatus();
}

void MainWindow::showUnattended() {
  m_unattended = true;
  m_imageSaver->setUnattended(true);
  m_modelExporter->setUnattended(true);
  m_turntable->setUnattended(true);
  m_frameSequence->setUnattended(true);
  m_imageRender->setUnattended(true);
  m_notices->setUnattended(true);
  m_session->setPlayOnOpen(false);  // the run's defaults: a scene opened rests, unless --play
  m_overlays->setUnattended(true);
  m_displayMenu->setUnattended(true);
  // the defaults, and the whole window the view's: a run's numbers don't hang on the last one's choices
  m_renderPanel->useDefaults();
  m_sidebar->hide();
  m_library->hide();
  setAttribute(Qt::WA_ShowWithoutActivating);
  setWindowFlag(Qt::WindowDoesNotAcceptFocus);
  show();
  lower();
}

void MainWindow::setDialOnceDrawn() {
  const session::Session::SceneInfo& scene = m_session->sceneInfo();
  if(scene.loading || scene.triangles == 0)
    return;  // the scene, or the dial, is still on its way
  const auto& [dial, value] = *m_dialWhenDrawn;
  if(m_dialSet) {
    LOGI("Dial: %s set to %g: reshaped in %.1f ms, drawn %.0f ms after it was set\n", dial.c_str(), double(value),
         scene.shapedMs, scene.drawnMs);
    m_dialWhenDrawn.reset();
    return;
  }
  // the first DAZ figure's, selected, set as its Morphs tab sets it
  const doc::Scene& document = *m_session->document().scene;
  const auto figure = std::ranges::find_if(document.props, [](const doc::Prop& prop) { return prop.figure != nullptr; });
  const std::string name = figure == document.props.end() ? std::string() : figure->figure->nameOf(dial);
  if(name.empty()) {
    LOGE("Dial: the scene has no DAZ figure with a dial %s\n", dial.c_str());
    m_dialWhenDrawn.reset();
    return;
  }
  m_session->setSelected(figure->id);
  m_session->setDials(figure->id, {{name, value}}, "Set " + name);
  m_dialSet = true;
}

void MainWindow::setPoseWhenDrawn(std::string bone, std::string kind, std::string axis, float value) {
  m_poseWhenDrawn = PoseWhenDrawn{.bone = std::move(bone), .kind = std::move(kind), .axis = std::move(axis), .value = value};
}

void MainWindow::setPoseOnceDrawn() {
  const session::Session::SceneInfo& scene = m_session->sceneInfo();
  if(scene.loading || scene.triangles == 0)
    return;  // the scene, or the pose, is still on its way
  PoseWhenDrawn& wanted = *m_poseWhenDrawn;
  if(wanted.set) {
    LOGI("Pose: %s %s %s set to %g: reshaped in %.1f ms, drawn %.0f ms after it was set\n", wanted.bone.c_str(),
         wanted.kind.c_str(), wanted.axis.c_str(), double(wanted.value), scene.shapedMs, scene.drawnMs);
    m_poseWhenDrawn.reset();
    return;
  }
  // the first DAZ figure's bone, picked as the Pose tab picks it (its gizmo drawn), its channel set
  const doc::Scene& document = *m_session->document().scene;
  const auto figure = std::ranges::find_if(document.props, [](const doc::Prop& prop) { return prop.figure != nullptr; });
  const daz::PoseBone* bone = figure == document.props.end() ? nullptr : figure->figure->poseRig().find(wanted.bone);
  const std::optional<int> kind = io::poseKindOf(wanted.kind);
  const std::optional<int> axis = io::poseAxisOf(wanted.axis);
  if(!bone || !kind || !axis) {
    LOGE("Pose: the scene has no DAZ figure with a bone %s, or %s %s is no channel\n", wanted.bone.c_str(),
         wanted.kind.c_str(), wanted.axis.c_str());
    m_poseWhenDrawn.reset();
    return;
  }
  m_sidebar->showTab("pose");  // the tab's list made and shown, the bone's group opened
  m_session->setPosing(true);
  m_session->selectBone(figure->id, uint32_t(bone - figure->figure->poseRig().bones.data()));
  const daz::PoseValue value{.bone = bone->id, .motion = daz::Motion(*kind), .axis = *axis, .value = wanted.value};
  m_session->setPose(figure->id, std::span(&value, 1), "Set " + bone->label);
  wanted.set = true;
}

void MainWindow::addDazAsset(const QString& file, const QString& kindName) {
  m_session->addDazAsset(file.toStdString(), kindName.toStdString());
  updateStatus();
}

void MainWindow::showLibrary() {
  m_library->show();
}

void MainWindow::openDialog() {
  if(!settleChanges())
    return;
  QSettings     settings;
  const QString path = QFileDialog::getOpenFileName(
      this, tr("Open"), settings.value(kOpenFolderKey).toString(),
      tr("Scenes and models (*.gltf *.glb *.fvscene);;glTF (*.gltf *.glb);;Figure Viewer scenes (*.fvscene)"));
  if(path.isEmpty())
    return;
  settings.setValue(kOpenFolderKey, QFileInfo(path).absolutePath());
  open(path);
}

void MainWindow::updateStatus() {
  // taken before any dialog: the status timer runs on under it, comes back here, and finds them gone
  const std::vector<std::string>              errors  = m_session->takeErrors();
  const std::vector<session::Session::Notice> notices = m_session->takeNotices();
  // what isn't a failure is a notice for a while (the log has it too), and a shape preset's in the
  // Library's status line as well, where it was put on; a failure a notice that stays until dismissed (the
  // old app's notices, where modal message boxes stood)
  for(const session::Session::Notice& notice : notices) {
    const QString text = QString::fromStdString(notice.text);
    using About        = session::Session::Notice::About;
    if(notice.about == About::ShapePreset || notice.about == About::PosePreset || notice.about == About::Wardrobe)
      m_library->showNote(text);
    if(!std::ranges::contains(errors, notice.text))  // a failure told where it was asked for: its error says it
      m_notices->notify(text, NoticeKind::Info, kSessionNote);
  }
  // an open's problems one notice, as the old app told them: how many, the first few, the rest in the log
  std::vector<QString> told;
  for(const std::string& error : errors)
    told.push_back(QString::fromStdString(error));
  const FoldedErrors folded = foldErrors(told);
  for(const QString& error : folded.unshown)
    LOGW("Notice (error, counted): %s\n", error.toStdString().c_str());
  for(const QString& error : folded.notices)
    m_notices->notify(error, NoticeKind::Error);
  // the drawing stopped for good: said once, and kept in the status bar (the log has it too)
  if(const std::string failure = m_viewport->viewport().failure(); !failure.empty()) {
    const QString text = QString::fromStdString(failure);
    if(!std::exchange(m_reportedFailure, true) && !m_unattended)
      m_notices->notify(text, NoticeKind::Error);
    m_status->setText(tr("%1 · %2").arg(QString::fromStdString(m_device.gpuName()), text));
    return;
  }

  const session::Session::SceneInfo& scene = m_session->sceneInfo();
  if(m_pickWhenDrawn && !scene.loading && scene.triangles > 0)
    m_session->pickAt(*std::exchange(m_pickWhenDrawn, std::nullopt));
  if(m_dialWhenDrawn)
    setDialOnceDrawn();
  if(m_poseWhenDrawn)
    setPoseOnceDrawn();
  QString sceneText;
  if(scene.shaping)
    sceneText = tr(" · shaping…");
  else if(scene.loading)
    sceneText = tr(" · loading %1…").arg(QString::fromStdString(scene.loadingName));
  else if(scene.triangles > 0)
    sceneText = tr(" · %1: %L2 triangles, %3 BLAS, %4 instances")
                    .arg(QString::fromStdString(scene.name))
                    .arg(scene.triangles)
                    .arg(scene.blases)
                    .arg(scene.instances);

  const render::Viewport::Stats stats = m_viewport->viewport().stats();
  const QString                 gpu   = QString::fromStdString(m_device.gpuName());
  QString                       frameText;
  if(!m_viewport->viewport().running())
    frameText = gpu;
  else if(stats.width == 0)
    frameText = tr("%1 · minimised").arg(gpu);
  else if(stats.pictureWidth != stats.width || stats.pictureHeight != stats.height)  // a picture of a size of its own
    frameText =
        tr("%1 · rendering %2 × %3%4").arg(gpu).arg(stats.pictureWidth).arg(stats.pictureHeight).arg(stats.idle ? tr(" · finished") : QString());
  else if(stats.idle)  // the picture is finished: nothing is drawn until something changes it
    frameText = tr("%1 · %2 × %3 · finished").arg(gpu).arg(stats.width).arg(stats.height);
  else if(stats.waiting)  // no frame until the still's denoiser has started
    frameText = tr("%1 · %2 × %3 · waiting for the denoiser").arg(gpu).arg(stats.width).arg(stats.height);
  else if(stats.sinceFrameMs > kBusyAfterMs)
    frameText =
        tr("%1 · %2 × %3 · render thread busy for %4 s").arg(gpu).arg(stats.width).arg(stats.height).arg(stats.sinceFrameMs / 1000.0, 0, 'f', 1);
  else
    frameText = tr("%1 · %2 × %3 · %4 fps (%5 ms)")
                    .arg(gpu)
                    .arg(stats.width)
                    .arg(stats.height)
                    .arg(stats.frameMs > 0 ? 1000.0 / stats.frameMs : 0.0, 0, 'f', 0)
                    .arg(stats.frameMs, 0, 'f', 2);
  // how far the light has come, and what a sample costs the GPU while it is still tracing
  if(m_viewport->viewport().running() && stats.width > 0) {
    if(stats.denoisedFromWidth > 0)
      frameText += tr(" · DLSS-RR from %1 × %2, traced in %3 ms")
                       .arg(stats.denoisedFromWidth)
                       .arg(stats.denoisedFromHeight)
                       .arg(stats.traceMs, 0, 'f', 1);
    else if(stats.samples < stats.maxSamples)
      frameText += tr(" · sample %1 of %2, %3 ms each").arg(stats.samples).arg(stats.maxSamples).arg(stats.traceMs, 0, 'f', 1);
    else
      frameText += tr(" · %1 samples").arg(stats.samples);
    if(stats.denoisedFromWidth == 0 && stats.stillDenoisedFrom > 0)
      frameText += tr(", denoised at %1").arg(stats.stillDenoisedFrom);
  }
  if(const QString selected = selectionName(); !selected.isEmpty())
    sceneText += tr(" · selected %1").arg(selected);
  m_status->setText(frameText + sceneText);
}

QString MainWindow::selectionName() const {
  const uint32_t id = m_session->selected();
  for(const doc::Prop& prop : m_session->document().scene->props) {
    if(prop.id != id)
      continue;
    QString                       name = QString::fromStdString(prop.name);
    const std::optional<uint32_t> node = m_session->selectedNode();
    if(node && prop.model && *node < prop.model->nodes.size() && !prop.model->nodes[*node].name.empty()
       && prop.model->nodes[*node].name != prop.name)
      name += tr(" › %1").arg(QString::fromStdString(prop.model->nodes[*node].name));
    // a figure's bone picked to pose
    if(const std::optional<uint32_t> bone = m_session->selectedBone();
       bone && prop.figure && *bone < prop.figure->poseRig().bones.size())
      name += tr(" › %1").arg(QString::fromStdString(prop.figure->poseRig().bones[*bone].label));
    return name;
  }
  return {};
}

}  // namespace fv::app
