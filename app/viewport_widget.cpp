#include "app/viewport_widget.hpp"

#include "engine/render/device.hpp"

#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>

namespace fv::app {

ViewportWidget::ViewportWidget(render::Device& device, QWidget* parent)
    : QWidget(parent)
    , m_device(device) {
  // A native window of its own (only this one: its ancestors stay Qt's), never painted by Qt
  setAttribute(Qt::WA_NativeWindow);
  setAttribute(Qt::WA_DontCreateNativeAncestors);
  setAttribute(Qt::WA_PaintOnScreen);
  setAttribute(Qt::WA_NoSystemBackground);
  setAttribute(Qt::WA_OpaquePaintEvent);
  setFocusPolicy(Qt::StrongFocus);
}

ViewportWidget::~ViewportWidget() {
  stop();
}

QString ViewportWidget::start() {
  const std::string error = m_viewport.start(m_device, reinterpret_cast<void*>(winId()));
  return QString::fromStdString(error);
}

void ViewportWidget::stop() {
  m_viewport.stop();
}

void ViewportWidget::setScene(std::shared_ptr<const scene::RenderScene> scene,
                              const scene::Bounds&                      bounds,
                              std::function<void(Built)>                done) {
  m_viewport.setScene(scene, bounds, [this, scene, done = std::move(done)](render::Viewport::Built built) {
    if(built.error.empty()) {
      std::lock_guard lock(m_drawnMutex);
      m_drawn = scene;
    }
    done({.error        = std::move(built.error),
          .triangles    = built.stats.triangles,
          .parts        = built.stats.parts,
          .blases       = built.stats.blases,
          .instances    = built.stats.instances,
          .textures     = built.stats.textures,
          .textureBytes = built.stats.textureBytes,
          .lights       = built.stats.lights,
          .emitters     = built.stats.emitters,
          .settling     = built.stats.settlingStrands,
          .buildMs      = built.stats.buildMs});
  });
}

std::shared_ptr<const scene::RenderScene> ViewportWidget::drawnScene() const {
  std::lock_guard lock(m_drawnMutex);
  return m_drawn;
}

void ViewportWidget::pick(glm::vec2 at, std::function<void(Pick)> done) {
  m_viewport.pick(at, [done = std::move(done)](render::Pick pick) {
    done({.hit = pick.hit, .prop = pick.prop, .node = pick.node, .part = pick.part, .position = pick.position});
  });
}

void ViewportWidget::paintEvent(QPaintEvent* /*event*/) {}

void ViewportWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  m_viewport.resized();
  if(m_session)
    m_session->setViewSize(float(width()), float(height()));
}

// The camera's placeholder controls (session::OrbitCamera): left drag orbits, middle drag pans, the
// wheel dollies, F frames the scene. A left click (ClickOrDrag) selects what is under it, or nothing;
// Esc selects nothing.
void ViewportWidget::mousePressEvent(QMouseEvent* event) {
  m_lastPointer = event->position();
  if(event->button() == Qt::LeftButton)
    m_left.press({float(event->position().x()), float(event->position().y())});
  setFocus();
}

void ViewportWidget::mouseMoveEvent(QMouseEvent* event) {
  const QPointF   delta = event->position() - m_lastPointer;
  const glm::vec2 drag  = m_left.move({float(event->position().x()), float(event->position().y())});
  m_lastPointer         = event->position();
  if(!m_session)
    return;
  if(event->buttons() & Qt::LeftButton) {
    if(drag != glm::vec2(0.0f))
      m_session->orbit(drag.x, drag.y);
  } else if(event->buttons() & Qt::MiddleButton)
    m_session->pan(float(delta.x()), float(delta.y()));
}

void ViewportWidget::mouseReleaseEvent(QMouseEvent* event) {
  if(event->button() != Qt::LeftButton)
    return;
  const glm::vec2 at(float(event->position().x()), float(event->position().y()));
  if(!m_left.release(at) || (m_clickTaker && m_clickTaker(event->position())))
    return;
  if(m_session && width() > 0 && height() > 0)
    m_session->pickAt(at / glm::vec2(float(width()), float(height())));
}

void ViewportWidget::wheelEvent(QWheelEvent* event) {
  constexpr float kEighthsOfADegreePerNotch = 120.0f;  // Qt's angleDelta for one notch of a wheel
  if(m_session)
    m_session->dolly(float(event->angleDelta().y()) / kEighthsOfADegreePerNotch);
  event->accept();
}

void ViewportWidget::keyPressEvent(QKeyEvent* event) {
  if(event->key() == Qt::Key_F && m_session)
    m_session->frameScene();
  else if(event->key() == Qt::Key_Escape && m_session)
    m_session->setSelected(0);
  else
    QWidget::keyPressEvent(event);
}

}  // namespace fv::app
