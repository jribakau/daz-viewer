#pragma once

#include "engine/render/viewport.hpp"

#include <QWidget>

namespace fv::render {
class Device;
}

namespace fv::app {

/// The window's viewport: a native child window that Qt never paints, which the engine's render
/// thread presents into with a swapchain of its own. Qt events reach the engine as posted commands.
class ViewportWidget final : public QWidget {
  Q_OBJECT

public:
  explicit ViewportWidget(render::Device& device, QWidget* parent = nullptr);
  ~ViewportWidget() override;

  /// Starts the engine drawing into this widget's native window. Call once the window is shown.
  /// @return what went wrong, for the user; empty on success
  [[nodiscard]] QString start();
  /// Stops the render thread and frees what it drew with. Must happen before the native window goes.
  void stop();

  render::Viewport&       viewport() { return m_viewport; }
  const render::Viewport& viewport() const { return m_viewport; }

  QPaintEngine* paintEngine() const override { return nullptr; }  // the engine draws, not Qt

protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;

private:
  render::Device&  m_device;
  render::Viewport m_viewport;
  QPointF          m_lastPointer;
};

}  // namespace fv::app
