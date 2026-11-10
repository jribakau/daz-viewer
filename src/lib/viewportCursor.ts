// The viewport's cursor, for an editor's scheme (Unity, Unreal; the renderer's camera_controls): a
// click selects, so an arrow at rest; Alt makes a drag move the camera, so a hand. Once a button is
// down, what that drag does.

export interface CursorInput {
  /** The buttons held on the viewport, as PointerEvent.buttons has them (1 left, 2 right, 4 middle). */
  buttons: number
  ctrl: boolean
  shift: boolean
  alt: boolean
  /** A click reads a pixel out, and none selects (Display › Pixel readout). */
  readout: boolean
  /** A Shift+drag would slide the selection over the scene. */
  canPlace: boolean
  /** Such a drag is under way. */
  placing: boolean
}

/**
 * Whether what is under the pointer is outlined (the renderer's hover): while Ctrl is held over the
 * viewport with no button down, which a Ctrl+click would put in the selection or take out. Not while
 * a click reads a pixel, nor during a Shift+drag's slide.
 */
export function hoverShown(s: { ctrl: boolean; inside: boolean; buttons: number; readout: boolean; placing: boolean }): boolean {
  return s.ctrl && s.inside && !s.buttons && !s.readout && !s.placing
}

/** The CSS cursor over the viewport. */
export function viewportCursor(s: CursorInput): string {
  if (s.placing) return 'move'
  if (s.buttons) {
    // the renderer's order (camera_controls::dragMotion): the left button first, then the middle
    if (s.buttons & 1) return s.alt ? 'grabbing' : s.readout ? 'crosshair' : 'default' // orbit; else a click or the gizmo's drag
    if (s.buttons & 4) return 'all-scroll' // pan
    return s.alt ? 'zoom-in' : 'none' // dolly; looking around and flying, as a game engine's editor hides it
  }
  if (s.readout) return 'crosshair'
  if (s.alt) return 'grab'
  if (s.shift && !s.ctrl && s.canPlace) return 'move'
  return 'default'
}
