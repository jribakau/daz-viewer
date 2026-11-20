#include "app/viewport_widget.hpp"

#include "engine/render/device.hpp"

namespace fv::app {

ViewportWidget::ViewportWidget(render::Device& device, QWidget* parent)
    : QWidget(parent)
    , m_device(device)
{
  // A native window of its own (only this one: its ancestors stay Qt's), never painted by Qt
  setAttribute(Qt::WA_NativeWindow);
  setAttribute(Qt::WA_DontCreateNativeAncestors);
  setAttribute(Qt::WA_PaintOnScreen);
  setAttribute(Qt::WA_NoSystemBackground);
  setAttribute(Qt::WA_OpaquePaintEvent);
  setFocusPolicy(Qt::StrongFocus);
}

ViewportWidget::~ViewportWidget()
{
  stop();
}

QString ViewportWidget::start()
{
  const std::string error = m_viewport.start(m_device, reinterpret_cast<void*>(winId()));
  return QString::fromStdString(error);
}

void ViewportWidget::stop()
{
  m_viewport.stop();
}

void ViewportWidget::paintEvent(QPaintEvent* /*event*/) {}

void ViewportWidget::resizeEvent(QResizeEvent* event)
{
  QWidget::resizeEvent(event);
  m_viewport.resized();
}

}  // namespace fv::app
