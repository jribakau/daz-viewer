#pragma once

#include "app/click.hpp"
#include "engine/render/viewport.hpp"
#include "engine/session/session.hpp"

#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>

namespace fv::render {
class Device;
}

namespace fv::app {

/// The window's viewport: a native child window that Qt never paints, which the engine's render
/// thread presents into with a swapchain of its own. It is what the session draws its document with
/// (session::Display), and it hands the session the mouse and the keys that move the camera, the
/// pointer over the Pose tab's gizmo and its drags, and while a figure walks (View › Walk the figure) the
/// keys that walk it, stepping it a display's frame at a time.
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
  /// The session's walk started or stopped: while a figure walks, the keys it holds walk it (W A S D or
  /// the arrows, Shift to run, Esc to stop) and a timer steps it; it takes the keyboard as it sets off
  void walkingChanged();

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
  void setGizmo(const scene::Gizmo& gizmo) override { m_viewport.setGizmo(gizmo); }
  void setMarkers(std::vector<scene::Marker> markers) override { m_viewport.setMarkers(std::move(markers)); }

protected:
  void paintEvent(QPaintEvent* event) override;
  void resizeEvent(QResizeEvent* event) override;
  void mousePressEvent(QMouseEvent* event) override;
  void mouseMoveEvent(QMouseEvent* event) override;
  void mouseReleaseEvent(QMouseEvent* event) override;
  void wheelEvent(QWheelEvent* event) override;
  void keyPressEvent(QKeyEvent* event) override;
  void keyReleaseEvent(QKeyEvent* event) override;
  void leaveEvent(QEvent* event) override;
  void focusOutEvent(QFocusEvent* event) override;

private:
  /// `at` (the widget's pixels) as a share of the view, as the session takes a point of it
  glm::vec2 shareOf(const QPointF& at) const;
  /// The cursor over the gizmo: a hand over a handle, a closed one dragging it
  void showGizmoCursor(bool over);
  /// Ends a drag of the gizmo at `at` (the view's share): its last move goes, then it is let go. Its
  /// release, or what stands for one that never came (a dialog took the mouse, the focus left)
  void endGizmoDrag(glm::vec2 at);
  /// What the walking keys held ask, to the session
  void sendWalk();
  /// Whether `event` is a key that walks a figure, taken as one while it walks (held or let go)
  bool walkKey(QKeyEvent* event, bool held);

  render::Device&              m_device;
  render::Viewport             m_viewport;
  session::Session*            m_session = nullptr;
  QPointF                      m_lastPointer;
  ClickOrDrag                  m_left;  // the left button's: a click selects, a drag orbits
  std::function<bool(QPointF)> m_clickTaker;
  // a drag of the gizmo's handle (a press took one): where the pointer last went, sent at most a frame apart
  bool      m_gizmoDrag = false;
  glm::vec2 m_gizmoAt{0.0f};
  QTimer    m_gizmoSend;
  QTimer    m_wheelEnd;  // the wheel's turns as one gesture, ended once it rests
  // a figure walked by the keys: the ways held (bits of walkKeyOf's), whether Shift is, and what steps it
  uint8_t m_walkKeys = 0;
  bool    m_walkRun  = false;
  QTimer  m_walkTicker;
};

}  // namespace fv::app
