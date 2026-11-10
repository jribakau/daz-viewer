// The viewport's cursor: what a click here would do while the pointer rests, what the drag is doing
// once it moves. An arrow where a click selects, a hand where it only moves the view.

export interface CursorInput {
  /** The buttons held on the viewport, as PointerEvent.buttons has them (1 left, 2 right, 4 middle). */
  buttons: number
  /** The pointer has moved since the press: a drag, no longer a click to come. */
  dragged: boolean
  ctrl: boolean
  shift: boolean
  /** A plain click selects (Display › Click to select). */
  clickSelects: boolean
  /** A click reads a pixel out, and none selects (Display › Pixel readout). */
  readout: boolean
  /** A Shift+drag would slide the selection over the scene. */
  canPlace: boolean
  /** Such a drag is under way. */
  placing: boolean
}

/**
 * Whether what is under the pointer is outlined (the renderer's hover): while Ctrl is held over the
 * viewport with no button down, where a Ctrl+click would select it. Not while a click reads a pixel,
 * nor during a Shift+drag's slide.
 */
export function hoverShown(s: { ctrl: boolean; inside: boolean; buttons: number; readout: boolean; placing: boolean }): boolean {
  return s.ctrl && s.inside && !s.buttons && !s.readout && !s.placing
}

/** The CSS cursor over the viewport. */
export function viewportCursor(s: CursorInput): string {
  if (s.placing) return 'move'
  // what a click does: read a pixel, or select; null where it does nothing but start a drag
  const click = s.readout ? 'crosshair' : s.ctrl || s.clickSelects ? 'default' : null
  if (s.buttons) {
    // a left press that may yet be a click keeps the click's cursor until it moves
    if (s.buttons === 1 && !s.dragged && click) return click
    // the renderer's order (camera_controls::dragMotion): the left button first, then the middle
    if (s.buttons & 1) return s.ctrl ? 'all-scroll' : 'grabbing' // pan, orbit
    if (s.buttons & 4) return 'all-scroll' // pan
    return 'zoom-in' // dolly, and flying with W A S D
  }
  if (s.shift && !s.ctrl && s.canPlace && !s.readout) return 'move'
  return click ?? 'grab'
}
