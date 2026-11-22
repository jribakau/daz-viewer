#include "app/viewport_widget.hpp"

#include "engine/render/device.hpp"

#include <QCursor>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QWheelEvent>

namespace fv::app {

namespace {
// How long a drag of the gizmo's pointer moves wait for the others of the same frame before the last
// is sent, ms: a mouse reports far faster than a figure is reposed and drawn
constexpr int kGizmoSendMs = 16;
// How long the wheel rests before its turns are one gesture ended, ms: a notch's turns come tens of ms
// apart, and a pause this long reads as done (the history's merge window, which its old moves took)
constexpr int kWheelPauseMs = int(doc::History::kMergeWindow.count());
}  // namespace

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
  setMouseTracking(true);  // the gizmo's handle under the pointer is lit
  m_gizmoSend.setSingleShot(true);
  connect(&m_gizmoSend, &QTimer::timeout, this, [this] {
    if(m_session && m_gizmoDrag)
      m_session->dragGizmo(m_gizmoAt);
  });
  m_wheelEnd.setSingleShot(true);
  m_wheelEnd.setInterval(kWheelPauseMs);
  connect(&m_wheelEnd, &QTimer::timeout, this, [this] {
    if(m_session)
      m_session->endViewGesture();
  });
}

glm::vec2 ViewportWidget::shareOf(const QPointF& at) const {
  return glm::vec2(float(at.x()), float(at.y())) / glm::max(glm::vec2(float(width()), float(height())), glm::vec2(1.0f));
}

void ViewportWidget::showGizmoCursor(bool over) {
  const Qt::CursorShape shape = m_gizmoDrag ? Qt::ClosedHandCursor : over ? Qt::OpenHandCursor : Qt::ArrowCursor;
  if(cursor().shape() != shape)
    setCursor(shape);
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
          .buildMs      = built.stats.buildMs,
          .dropped      = built.dropped,
          .update       = built.stats.update()});
  });
}

void ViewportWidget::pick(glm::vec2 at, std::function<void(Pick)> done) {
  m_viewport.pick(at, [done = std::move(done)](render::Pick pick) {
    done({.hit = pick.hit, .prop = pick.prop, .node = pick.node, .part = pick.part, .position = pick.position, .held = pick.held});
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
// wheel dollies (a pause ends its gesture), F frames (the View menu's). A left click (ClickOrDrag) selects what is under it, or nothing;
// Esc selects nothing. A left press on a handle of the Pose tab's gizmo drags it instead, the handle
// under the pointer lit.
void ViewportWidget::mousePressEvent(QMouseEvent* event) {
  m_lastPointer = event->position();
  setFocus();
  // a press on a handle of the gizmo drags it: no click, no orbit
  if(event->button() == Qt::LeftButton && m_session && m_session->pressGizmo(shareOf(event->position()))) {
    m_gizmoDrag = true;
    m_gizmoAt   = shareOf(event->position());
    showGizmoCursor(true);
    return;
  }
  if(event->button() == Qt::LeftButton)
    m_left.press({float(event->position().x()), float(event->position().y())});
}

void ViewportWidget::mouseMoveEvent(QMouseEvent* event) {
  const QPointF   delta = event->position() - m_lastPointer;
  const glm::vec2 drag  = m_left.move({float(event->position().x()), float(event->position().y())});
  m_lastPointer         = event->position();
  if(!m_session)
    return;
  if(m_gizmoDrag && !(event->buttons() & Qt::LeftButton)) {
    // its release never came here (a dialog took it): the drag ends where it last was, and this is a hover
    endGizmoDrag(m_gizmoAt);
  } else if(m_gizmoDrag) {
    m_gizmoAt = shareOf(event->position());
    if(!m_gizmoSend.isActive())
      m_gizmoSend.start(kGizmoSendMs);
    return;
  }
  if(event->buttons() == Qt::NoButton) {
    showGizmoCursor(m_session->hoverGizmo(shareOf(event->position())));
    return;
  }
  if(event->buttons() & Qt::LeftButton) {
    if(drag != glm::vec2(0.0f))
      m_session->orbit(drag.x, drag.y);
  } else if(event->buttons() & Qt::MiddleButton)
    m_session->pan(float(delta.x()), float(delta.y()));
}

void ViewportWidget::mouseReleaseEvent(QMouseEvent* event) {
  // a drag of the view has ended: the camera looked through moves in another step after it
  if(m_session && (event->button() == Qt::LeftButton || event->button() == Qt::MiddleButton))
    m_session->endViewGesture();
  if(event->button() != Qt::LeftButton)
    return;
  if(m_gizmoDrag) {
    endGizmoDrag(shareOf(event->position()));
    return;
  }
  const glm::vec2 at(float(event->position().x()), float(event->position().y()));
  if(!m_left.release(at) || (m_clickTaker && m_clickTaker(event->position())))
    return;
  if(m_session && width() > 0 && height() > 0)
    m_session->pickAt(at / glm::vec2(float(width()), float(height())));
}

void ViewportWidget::endGizmoDrag(glm::vec2 at) {
  // its last move goes now, then the drag ends
  m_gizmoSend.stop();
  m_gizmoDrag = false;
  if(!m_session)
    return;
  m_session->dragGizmo(at);
  m_session->releaseGizmo();
  showGizmoCursor(m_session->hoverGizmo(at));
}

void ViewportWidget::focusOutEvent(QFocusEvent* event) {
  QWidget::focusOutEvent(event);
  if(m_session)
    m_session->endViewGesture();  // a drag's release won't come here
  // the focus gone mid-drag (another window, a dialog): the release won't come here, so the drag ends
  if(m_gizmoDrag)
    endGizmoDrag(m_gizmoAt);
}

void ViewportWidget::wheelEvent(QWheelEvent* event) {
  constexpr float kEighthsOfADegreePerNotch = 120.0f;  // Qt's angleDelta for one notch of a wheel
  if(m_session) {
    m_session->dolly(float(event->angleDelta().y()) / kEighthsOfADegreePerNotch);
    m_wheelEnd.start();  // the turns until it pauses are one gesture: the camera looked through moves once
  }
  event->accept();
}

void ViewportWidget::leaveEvent(QEvent* event) {
  QWidget::leaveEvent(event);
  if(m_session && !m_gizmoDrag)
    m_session->hoverGizmo(glm::vec2(-1.0f));  // off the view: no handle is under the pointer
}

void ViewportWidget::keyPressEvent(QKeyEvent* event) {
  // F and Shift+F are the View menu's (the selection, or everything), as its shortcuts come first
  if(event->key() == Qt::Key_Escape && m_session)
    m_session->setSelected(0);
  else
    QWidget::keyPressEvent(event);
}

}  // namespace fv::app
