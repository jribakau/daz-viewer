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
  m_viewport.setScene(std::move(scene), bounds, [done = std::move(done)](render::Viewport::Built built) {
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

void ViewportWidget::paintEvent(QPaintEvent* /*event*/) {}

void ViewportWidget::resizeEvent(QResizeEvent* event) {
  QWidget::resizeEvent(event);
  m_viewport.resized();
  if(m_session)
    m_session->setViewSize(float(width()), float(height()));
}

// The camera's placeholder controls (session::OrbitCamera): left drag orbits, middle drag pans, the
// wheel dollies, F frames the scene.
void ViewportWidget::mousePressEvent(QMouseEvent* event) {
  m_lastPointer = event->position();
  setFocus();
}

void ViewportWidget::mouseMoveEvent(QMouseEvent* event) {
  const QPointF delta = event->position() - m_lastPointer;
  m_lastPointer       = event->position();
  if(!m_session)
    return;
  if(event->buttons() & Qt::LeftButton)
    m_session->orbit(float(delta.x()), float(delta.y()));
  else if(event->buttons() & Qt::MiddleButton)
    m_session->pan(float(delta.x()), float(delta.y()));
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
  else
    QWidget::keyPressEvent(event);
}

}  // namespace fv::app
