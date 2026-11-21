#include "app/main_window.hpp"

#include "app/folders.hpp"
#include "app/image_saver.hpp"
#include "app/render_panel.hpp"
#include "app/sidebar.hpp"
#include "app/stage_panels.hpp"
#include "app/viewport_widget.hpp"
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
#include <QSettings>
#include <QStatusBar>

#include <chrono>
#include <cmath>
#include <utility>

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
  m_sidebar = new Sidebar(this);
  m_renderPanel =
      new RenderPanel([this](const render::RenderSettings& settings) { m_viewport->viewport().setSettings(settings); });
  m_lightPanel  = new LightPanel(*m_session);
  m_cameraPanel = new CameraPanel(*m_session);
  m_sidebar->addTab("light", tr("Light"),
                    tr("What lights the scene: the environment, the sun, the background and ground"), m_lightPanel);
  m_sidebar->addTab("camera", tr("Camera"), tr("The lens, and the exposure the picture is developed with"), m_cameraPanel);
  m_sidebar->addTab("render", tr("Render"), tr("How the renderer draws: the moving view, the still, the display"), m_renderPanel);
  // a scene file sets the light, the look and the view: the tabs show them
  m_session->setStageListener([this] {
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
  m_imageSaver = new ImageSaver(*this, m_viewport->viewport());
  buildMenus();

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
  file->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::openDialog);
  file->addSeparator();
  file->addAction(tr("Save &Image..."), QKeySequence(Qt::CTRL | Qt::Key_E), m_imageSaver, &ImageSaver::saveDialog);
  file->addSeparator();
  file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

  QMenu* view = menuBar()->addMenu(tr("&View"));
  view->addAction(tr("&Frame the scene"), QKeySequence(Qt::Key_F), this, [this] { m_session->frameScene(); });
  buildFrameMenu(view->addMenu(tr("F&rame guide")));
  view->addSeparator();
  QAction* sidebar = m_sidebar->toggleViewAction();
  sidebar->setText(tr("&Sidebar"));
  view->addAction(sidebar);

  QMenu* debug = menuBar()->addMenu(tr("&Debug"));
  debug->addAction(tr("&Stall the render thread for %1 s").arg(kStallTest.count()), this,
                   [this] { m_viewport->viewport().stall(kStallTest); });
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
  // the defaults, and the whole window the view's: a run's numbers don't hang on the last one's choices
  m_renderPanel->useDefaults();
  m_sidebar->hide();
  setAttribute(Qt::WA_ShowWithoutActivating);
  setWindowFlag(Qt::WindowDoesNotAcceptFocus);
  show();
  lower();
}

void MainWindow::openDialog() {
  QSettings     settings;
  const QString path = QFileDialog::getOpenFileName(
      this, tr("Open"), settings.value("open/folder").toString(),
      tr("Scenes and models (*.gltf *.glb *.fvscene);;glTF (*.gltf *.glb);;Figure Viewer scenes (*.fvscene)"));
  if(path.isEmpty())
    return;
  settings.setValue("open/folder", QFileInfo(path).absolutePath());
  open(path);
}

void MainWindow::updateStatus() {
  // taken before any dialog: the status timer runs on under it, comes back here, and finds them gone
  for(const std::string& error : m_session->takeErrors()) {
    if(m_unattended)
      LOGE("Open: %s\n", error.c_str());
    else
      QMessageBox::warning(this, tr("Open"), QString::fromStdString(error));
  }
  // the drawing stopped for good: said once, and kept in the status bar (the log has it too)
  if(const std::string failure = m_viewport->viewport().failure(); !failure.empty()) {
    const QString text = QString::fromStdString(failure);
    if(!std::exchange(m_reportedFailure, true) && !m_unattended)
      QMessageBox::critical(this, tr("Viewport"), text);
    m_status->setText(tr("%1 · %2").arg(QString::fromStdString(m_device.gpuName()), text));
    return;
  }

  const session::Session::SceneInfo& scene = m_session->sceneInfo();
  if(m_pickWhenDrawn && !scene.loading && scene.triangles > 0)
    m_session->pickAt(*std::exchange(m_pickWhenDrawn, std::nullopt));
  QString sceneText;
  if(scene.loading)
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
    return name;
  }
  return {};
}

}  // namespace fv::app
