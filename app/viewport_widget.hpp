#pragma once

#include "app/click.hpp"
#include "engine/render/viewport.hpp"
#include "engine/session/session.hpp"

#include <QWidget>

#include <functional>
#include <memory>
#include <mutex>

namespace fv::render {
class Device;
}

namespace fv::app {

/// The window's viewport: a native child window that Qt never paints, which the engine's render
/// thread presents into with a swapchain of its own. It is what the session draws its document with
/// (session::Display), and it hands the session the mouse and the keys that move the camera.
class ViewportWidget final : public QWidget, public session::Display {
  Q_OBJECT

public:
  explicit ViewportWidget(render::Device& device, QWidget* parent = nullptr);
  ~ViewportWidget() override;

  /// Starts the engine drawing into this widget's native window. Call once the window is shown.
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] QString start();
  /// Stops the render thread and frees what it drew with. Must happen before the native window goes.
  void stop();
  /// Where the camera's moves and the view's size go from now on
  void setSession(session::Session* session) { m_session = session; }
  /// What a left click (not a drag) at a point of it does before it selects: true takes it (the pixel
  /// readout's), and nothing is selected
  void setClickTaker(std::function<bool(QPointF)> taker) { m_clickTaker = std::move(taker); }
  /// The scene drawn last, as it was sent: what a pick's placement is of (render::Pick::placement);
  /// none before one
  std::shared_ptr<const scene::RenderScene> drawnScene() const;

  render::Viewport&       viewport() { return m_viewport; }
  const render::Viewport& viewport() const { return m_viewport; }

  QPaintEngine* paintEngine() const override { return nullptr; }  // the engine draws, not Qt

  // session::Display: to the viewport
  void setStage(const scene::Stage& stage) override { m_viewport.setStage(stage); }
  void setFraming(const scene::Framing& framing) override { m_viewport.setFraming(framing); }
  void setScene(std::shared_ptr<const scene::RenderScene> scene, const scene::Bounds& bounds, std::function<void(Built)> done) override;
  void setEnvironmentImage(std::shared_ptr<const scene::EnvironmentImage> image, std::function<void(std::string)> done) override {
    m_viewport.setEnvironmentImage(std::move(image), std::move(done));
  }
  void pick(glm::vec2 at, std::function<void(Pick)> done) override;
  void setSelection(uint32_t prop) override { m_viewport.setSelection(prop); }

protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

private:
  render::Device&                           m_device;
  render::Viewport                          m_viewport;
  session::Session*                         m_session = nullptr;
  QPointF                                   m_lastPointer;
  ClickOrDrag                               m_left;  // the left button's: a click selects, a drag orbits
  std::function<bool(QPointF)>              m_clickTaker;
  mutable std::mutex                        m_drawnMutex;  // the scene drawn comes from the render or the build thread
  std::shared_ptr<const scene::RenderScene> m_drawn;
};

}  // namespace fv::app
