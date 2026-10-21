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
