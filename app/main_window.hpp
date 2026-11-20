#pragma once

#include <QMainWindow>
#include <QTimer>

class QLabel;

namespace fv::render {
class Device;
}

namespace fv::app {

class ViewportWidget;

/// Figure Viewer's window: the viewport in the middle, the panels docked around it, the menus, and a
/// status bar with what the viewport is drawing.
class MainWindow final : public QMainWindow {
  Q_OBJECT

public:
  explicit MainWindow(render::Device& device);
  ~MainWindow() override;

  /// Starts the viewport's render thread. Call once the window is shown.
  /// @return what went wrong, for the user; empty on success
  QString startViewport();
  /// Opens a .gltf or .glb: imported on the viewport's loader, then drawn in place of the scene.
  void open(const QString& path);

protected:
  void closeEvent(QCloseEvent* event) override;

private:
  void buildDocks();
  void buildMenus();
  void openDialog();
  void updateStatus();

  render::Device& m_device;
  ViewportWidget* m_viewport = nullptr;
  QLabel*         m_status   = nullptr;
  QTimer          m_statusTimer;
  uint64_t        m_seenSceneGeneration = 0;  // the last load whose outcome was shown
};

}  // namespace fv::app
