// The arithmetic of a virtual grid: of a long list laid out in rows of equal height, only the rows
// in view (and a few either side) are rendered, and padding stands in for the rest, so a library
// of tens of thousands of items costs what one screenful does.

/** Columns of at least `min` px, `gap` apart, that fit in `width`: what CSS `repeat(auto-fill, minmax(min, 1fr))` makes. */
export function fitColumns(width: number, min: number, gap: number): number {
  return Math.max(1, Math.floor((width + gap) / (min + gap)))
}

export interface GridWindow {
  /** Items [start, end) to render. */
  start: number
  end: number
  /** Padding above and below them, standing in for the rows not rendered. */
  before: number
  after: number
}

/**
 * The items of a `count`-item grid of `columns` columns to render, with rows `pitch` px apart
 * (a row's height plus the gap), when the viewport shows `height` px starting `top` px below the
 * grid's top edge (negative while the grid starts below the viewport's top). `overscan` rows are
 * added either side, so a fast scroll doesn't show the padding.
 */
export function gridWindow(count: number, columns: number, pitch: number, top: number, height: number, overscan = 2): GridWindow {
  const rows = Math.ceil(count / columns)
  if (!rows || pitch <= 0) return { start: 0, end: count, before: 0, after: 0 }
  const first = Math.min(rows, Math.max(0, Math.floor(top / pitch) - overscan))
  const last = Math.max(first, Math.min(rows, Math.ceil((top + height) / pitch) + overscan))
  return { start: Math.min(count, first * columns), end: Math.min(count, last * columns), before: first * pitch, after: (rows - last) * pitch }
}

/** A full-width row inserted after `afterRow` (0-based), `height` px tall. */
export interface GridTray {
  afterRow: number
  height: number
}

/** Where row `row` starts when a tray pushes every row below it down. */
export function rowTop(row: number, pitch: number, tray?: GridTray): number {
  return row * pitch + (tray && row > tray.afterRow ? tray.height : 0)
}

export interface PlacedWindow {
  /** Items [start, end) to render. */
  start: number
  end: number
  /** The grid's full height, tray included. */
  span: number
}

/**
 * Like `gridWindow` for cards positioned absolutely, so a tray can sit under one row without
 * every card below it changing height. `top` may be negative while the grid starts below the
 * viewport. Until `pitch` is known, everything is rendered.
 */
export function placedWindow(count: number, columns: number, pitch: number, top: number, height: number, tray?: GridTray, overscan = 2): PlacedWindow {
  const rows = Math.ceil(count / Math.max(1, columns))
  const span = rows * pitch + (tray && rows ? tray.height : 0)
  if (!rows || pitch <= 0) return { start: 0, end: count, span: 0 }
  const view0 = top - overscan * pitch
  const view1 = top + height + overscan * pitch
  let lo = 0
  let hi = rows
  while (lo < hi) {
    const mid = (lo + hi) >> 1
    if (rowTop(mid, pitch, tray) + pitch <= view0) lo = mid + 1
    else hi = mid
  }
  const first = lo
  lo = first
  hi = rows
  while (lo < hi) {
    const mid = (lo + hi) >> 1
    if (rowTop(mid, pitch, tray) < view1) lo = mid + 1
    else hi = mid
  }
  const last = lo
  return { start: Math.min(count, first * columns), end: Math.min(count, last * columns), span }
}
