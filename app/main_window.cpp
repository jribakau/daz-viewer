#include "app/main_window.hpp"

#include "app/viewport_widget.hpp"
#include "engine/render/device.hpp"

#include <nvutils/logger.hpp>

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

namespace fv::app {

namespace {
constexpr int    kStatusIntervalMs = 500;                      // how often the status bar reads the viewport's stats
constexpr auto   kStallTest        = std::chrono::seconds(5);  // Debug › Stall: as long as a cold shader build
constexpr QSize  kDefaultSize{1600, 900};
constexpr double kBusyAfterMs = 250;  // no frame for this long: the status bar says the render thread is busy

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
  view->addSeparator();
  QAction* vsync = view->addAction(tr("&Vsync"));
  vsync->setCheckable(true);
  vsync->setChecked(true);
  connect(vsync, &QAction::toggled, this, [this](bool on) { m_viewport->viewport().setVsync(on); });

  QMenu* debug = menuBar()->addMenu(tr("&Debug"));
  debug->addAction(tr("&Stall the render thread for %1 s").arg(kStallTest.count()), this,
                   [this] { m_viewport->viewport().stall(kStallTest); });
}

void MainWindow::open(const QString& path) {
  m_viewport->viewport().load(std::filesystem::path(path.toStdWString()));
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
  const QString path =
      QFileDialog::getOpenFileName(this, tr("Open"), settings.value("open/folder").toString(), tr("glTF (*.gltf *.glb)"));
  if(path.isEmpty())
    return;
  settings.setValue("open/folder", QFileInfo(path).absolutePath());
  open(path);
}

void MainWindow::updateStatus() {
  const render::Viewport::SceneInfo scene = m_viewport->viewport().sceneInfo();
  if(scene.generation != m_seenSceneGeneration) {
    m_seenSceneGeneration = scene.generation;
    if(!scene.error.empty() && m_unattended)
      LOGE("Open: %s\n", scene.error.c_str());
    else if(!scene.error.empty())
      QMessageBox::warning(this, tr("Open"), QString::fromStdString(scene.error));
  }
  QString sceneText;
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
