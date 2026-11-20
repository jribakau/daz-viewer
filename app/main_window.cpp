#include "app/main_window.hpp"

#include "app/viewport_widget.hpp"
#include "engine/render/device.hpp"

#include <nvutils/logger.hpp>

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QDockWidget>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QLabel>
#include <QMenuBar>
#include <QSettings>
#include <QStatusBar>

#include <chrono>
#include <cmath>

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

// The frame guide's aspect as last chosen (View › Frame guide); none until one is
float savedFrameAspect() {
  return QSettings().value(kFrameAspectKey, kNoFrame).toFloat();
}

QLabel* placeholder(const QString& text) {
  auto* label = new QLabel(text);
  label->setAlignment(Qt::AlignCenter);
  label->setEnabled(false);
  label->setMinimumWidth(220);
  return label;
}
}  // namespace

MainWindow::MainWindow(render::Device& device)
    : m_device(device) {
  setWindowTitle(QApplication::applicationName());
  m_viewport = new ViewportWidget(device, this);
  setCentralWidget(m_viewport);
  buildDocks();
  buildMenus();

  m_status = new QLabel(this);
  statusBar()->addWidget(m_status);
  connect(&m_statusTimer, &QTimer::timeout, this, &MainWindow::updateStatus);
  m_statusTimer.start(kStatusIntervalMs);

  QSettings settings;
  if(!restoreGeometry(settings.value("window/geometry").toByteArray()))
    resize(kDefaultSize);
  restoreState(settings.value("window/state").toByteArray());
}

MainWindow::~MainWindow() {
  m_viewport->stop();
}

QString MainWindow::startViewport() {
  const QString error = m_viewport->start();
  m_viewport->viewport().setFrameAspect(savedFrameAspect());
  updateStatus();
  return error;
}

void MainWindow::closeEvent(QCloseEvent* event) {
  QSettings settings;
  settings.setValue("window/geometry", saveGeometry());
  settings.setValue("window/state", saveState());
  m_statusTimer.stop();
  m_viewport->stop();  // before the native window goes
  event->accept();
}

void MainWindow::buildDocks() {
  auto* outliner = new QDockWidget(tr("Outliner"), this);
  outliner->setObjectName("outliner");
  outliner->setWidget(placeholder(tr("No scene")));
  addDockWidget(Qt::LeftDockWidgetArea, outliner);

  auto* properties = new QDockWidget(tr("Properties"), this);
  properties->setObjectName("properties");
  properties->setWidget(placeholder(tr("Nothing selected")));
  addDockWidget(Qt::RightDockWidgetArea, properties);
}

void MainWindow::buildMenus() {
  QMenu* file = menuBar()->addMenu(tr("&File"));
  file->addAction(tr("&Open..."), QKeySequence::Open, this, &MainWindow::openDialog);
  file->addSeparator();
  file->addAction(tr("&Quit"), QKeySequence::Quit, this, &QWidget::close);

  QMenu* view = menuBar()->addMenu(tr("&View"));
  for(QDockWidget* dock : findChildren<QDockWidget*>())
    view->addAction(dock->toggleViewAction());
  view->addSeparator();
  view->addAction(tr("&Frame the scene"), QKeySequence(Qt::Key_F), this, [this] { m_viewport->viewport().frameScene(); });
  buildFrameMenu(view->addMenu(tr("F&rame guide")));
  view->addSeparator();
  QAction* vsync = view->addAction(tr("&Vsync"));
  vsync->setCheckable(true);
  vsync->setChecked(true);
  connect(vsync, &QAction::toggled, this, [this](bool on) { m_viewport->viewport().setVsync(on); });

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
      m_viewport->viewport().setFrameAspect(aspect);
    });
  };
  add(tr("None"), kNoFrame, tr("The view's own shape"));
  menu->addSeparator();
  for(const FrameShape& shape : kFrameShapes)
    add(QString::fromUtf8(shape.label), shape.aspect, tr(shape.title));
  menu->setToolTipsVisible(true);
}

void MainWindow::open(const QString& path) {
  const std::filesystem::path file(path.toStdWString());
  if(QFileInfo(path).suffix().compare("fvscene", Qt::CaseInsensitive) == 0)
    m_viewport->viewport().openSceneFile(file);
  else
    m_viewport->viewport().load(file);
  updateStatus();
}

void MainWindow::showUnattended() {
  m_unattended = true;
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
  for(const std::string& error : m_viewport->viewport().takeErrors()) {
    if(m_unattended)
      LOGE("Open: %s\n", error.c_str());
    else
      QMessageBox::warning(this, tr("Open"), QString::fromStdString(error));
  }
  const render::Viewport::SceneInfo scene = m_viewport->viewport().sceneInfo();
  QString                           sceneText;
  if(scene.loading)
    sceneText = tr(" · loading %1…").arg(QString::fromStdString(scene.name));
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
  m_status->setText(frameText + sceneText);
}

}  // namespace fv::app
