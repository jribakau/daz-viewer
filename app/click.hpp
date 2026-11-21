#pragma once

#include <glm/glm.hpp>

namespace fv::app {

/// Tells a click in the viewport from a drag, for one button (the old app's Viewport.svelte): a press
/// released before the pointer has gone farther than kSlop from where it went down is a click; once it
/// goes past that, the press is a drag until it is released, and the drag moves from where it went
/// down, so nothing of it is lost. Until then the drag moves nothing: a click leaves the view, and the
/// still, as they were.
class ClickOrDrag {
public:
  /// How far the pointer may wander from where the button went down and still click, in the view's
  /// (logical) pixels: the old app's 4, about a hand's tremor on a mouse button
  static constexpr float kSlop = 4.0f;

  /// The button went down at `at`
  void press(glm::vec2 at) {
    m_down     = at;
    m_last     = at;
    m_pressed  = true;
    m_dragging = false;
  }
  /// The pointer moved to `at`: how far the drag moves this time; zero unless the button is down and
  /// the press has become a drag
  glm::vec2 move(glm::vec2 at) {
    if(!m_pressed)
      return glm::vec2(0.0f);
    if(!m_dragging && glm::distance(at, m_down) <= kSlop)
      return glm::vec2(0.0f);
    m_dragging           = true;
    const glm::vec2 step = at - m_last;
    m_last               = at;
    return step;
  }
  /// The button came up at `at`: whether the press was a click
  bool release(glm::vec2 at) {
    const bool click = m_pressed && !m_dragging && glm::distance(at, m_down) <= kSlop;
    m_pressed        = false;
    m_dragging       = false;
    return click;
  }
  /// The button is down, and the pointer has gone past kSlop since
  bool dragging() const { return m_dragging; }

private:
  glm::vec2 m_down{0.0f};  // where the button went down
  glm::vec2 m_last{0.0f};  // where the drag last moved from
  bool      m_pressed  = false;
  bool      m_dragging = false;
};

}  // namespace fv::app
