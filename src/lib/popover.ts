// Where a popover goes beside the control that opened it. The sidebar is on the right of the window,
// so it opens below the control with their right edges lined up, flips above when only that side
// has room, and scrolls (maxHeight) when neither has. Pure, so the tests can run it.

export interface Box {
  left: number
  top: number
  right: number
  bottom: number
}

export interface Placement {
  left: number
  top: number
  above: boolean
  /** The room on the side it opened on; the popover scrolls past it. */
  maxHeight: number
}

export function placePopover(anchor: Box, size: { w: number; h: number }, viewport: { w: number; h: number }, gap = 4, margin = 6): Placement {
  const left = Math.max(margin, Math.min(anchor.right - size.w, viewport.w - size.w - margin))
  const below = Math.max(0, viewport.h - anchor.bottom - gap - margin)
  const above = Math.max(0, anchor.top - gap - margin)
  if (size.h <= below) return { left, top: anchor.bottom + gap, above: false, maxHeight: below }
  if (size.h <= above) return { left, top: anchor.top - gap - size.h, above: true, maxHeight: above }
  // neither side holds it: the larger one, scrolling
  return below >= above ? { left, top: anchor.bottom + gap, above: false, maxHeight: below } : { left, top: margin, above: true, maxHeight: above }
}
