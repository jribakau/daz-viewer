#pragma once

#include <glm/glm.hpp>

#include <QMainWindow>
#include <QTimer>

#include <memory>
#include <optional>

class QLabel;
class QMenu;

namespace fv::render {
class Device;
}
namespace fv::session {
class Session;
}

namespace fv::app {

class CameraPanel;
class ImageSaver;
class LightPanel;
class RenderPanel;
class Sidebar;
class ViewportWidget;

/// Figure Viewer's window: the viewport, the menus, the sidebar (Sidebar: the Light, Camera and Render
/// tabs), and a status bar with what the viewport is drawing. It holds the session (the document being worked on), which the
/// menus, the viewport's mouse and keys, and the files opened all go through.
class MainWindow final : public QMainWindow {
  Q_OBJECT

public:
  explicit MainWindow(render::Device& device);
  ~MainWindow() override;

  /// Starts the viewport's render thread. Call once the window is shown.
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] QString startViewport();
  /// Opens a .gltf, .glb or .fvscene into the session (session::Session::open)
  void open(const QString& path);
  /// Shows the window for an unattended run (--smoke): behind the other windows, never taking the
  /// focus. From then on nothing waits on a dialog: a failed open is logged as an error instead.
  void showUnattended();
  /// File › Save Image's: what saves the picture the viewport shows
  ImageSaver& imageSaver() { return *m_imageSaver; }
  /// Once the scene opened is drawn, selects what is under `at` in the view as a click there would
  /// (session::Session::pickAt), for an unattended run (--pick) to try the GPU's pick; the log says
  /// what it selected
  void pickWhenDrawn(glm::vec2 at) { m_pickWhenDrawn = at; }

protected:
  void closeEvent(QCloseEvent* event) override;

private:
  void buildMenus();
  void buildFrameMenu(QMenu* menu);
  void openDialog();
  void updateStatus();
  /// The selected prop's name, and the node a click met it at where that has a name of its own; empty
  /// for none
  QString selectionName() const;

  render::Device&                   m_device;
  ViewportWidget*                   m_viewport    = nullptr;
  Sidebar*                          m_sidebar     = nullptr;
  LightPanel*                       m_lightPanel  = nullptr;  // m_sidebar's
  CameraPanel*                      m_cameraPanel = nullptr;  // m_sidebar's
  RenderPanel*                      m_renderPanel = nullptr;  // m_sidebar's
  std::unique_ptr<session::Session> m_session;                // draws with m_viewport
  QLabel*                           m_status = nullptr;
  QTimer                            m_statusTimer;
  ImageSaver*                       m_imageSaver      = nullptr;  // a child: File › Save Image
  bool                              m_unattended      = false;
  bool                              m_reportedFailure = false;  // the viewport's failure() has been shown
  std::optional<glm::vec2>          m_pickWhenDrawn;            // pickWhenDrawn's, until it is picked
};

}  // namespace fv::app
