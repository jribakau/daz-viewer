// The library's virtual grid: as many columns as CSS auto-fill would make, and for any scroll
// position a run of whole rows that covers the viewport, with padding that keeps the grid as tall
// as all its rows.

import { describe, expect, it } from 'vitest'
import { fitColumns, gridWindow, placedWindow, rowTop } from '../../src/components/virtualGrid'

describe('virtual grid', () => {
  it('fits columns as repeat(auto-fill, minmax(min, 1fr)) does', () => {
    // seven 120 px columns and six 10 px gaps take exactly 900 px
    expect(fitColumns(900, 120, 10)).toBe(7)
    expect(fitColumns(899, 120, 10)).toBe(6)
    expect(fitColumns(1000, 120, 10)).toBe(7)
    // too narrow for one, or not laid out yet: still one
    expect(fitColumns(50, 120, 10)).toBe(1)
    expect(fitColumns(0, 120, 10)).toBe(1)
  })

  it('renders whole rows that cover the viewport, wherever it is', () => {
    let seed = 3
    const rnd = () => ((seed = (seed * 16807) % 2147483647) / 2147483647)
    for (let k = 0; k < 2000; k++) {
      const count = Math.floor(rnd() * 5000)
      const columns = 1 + Math.floor(rnd() * 9)
      const pitch = 50 + rnd() * 200
      const height = 100 + rnd() * 900
      const rows = Math.ceil(count / columns)
      // from above the grid to past its end
      const top = (rnd() * 1.2 - 0.1) * rows * pitch
      const w = gridWindow(count, columns, pitch, top, height)
      // a run of whole rows, or nothing when the viewport is past the end
      if (w.start < count) expect(w.start % columns).toBe(0)
      expect(w.start).toBeLessThanOrEqual(w.end)
      expect(w.end).toBeLessThanOrEqual(count)
      // the padding and the rendered rows add up to the whole grid
      const shownRows = Math.ceil((w.end - w.start) / columns)
      expect(w.before + shownRows * pitch + w.after).toBeCloseTo(rows * pitch, 6)
      if (w.start < count) expect(w.before).toBeCloseTo((w.start / columns) * pitch, 6)
      // every row in view is rendered
      const firstInView = Math.max(0, Math.floor(top / pitch))
      const lastInView = Math.min(rows, Math.ceil((top + height) / pitch))
      if (firstInView < lastInView) {
        // with two rows to spare either side, so a quick scroll doesn't show the padding
        expect(w.start).toBeLessThanOrEqual(Math.max(0, firstInView - 2) * columns)
        expect(w.end).toBeGreaterThanOrEqual(Math.min(count, (lastInView + 2) * columns))
        expect(w.end).toBeGreaterThanOrEqual(Math.min(count, lastInView * columns))
      }
      // and not much more: the overscan either side
      expect(shownRows).toBeLessThanOrEqual(Math.ceil(height / pitch) + 1 + 4)
    }
  })

  it('shifts rows below a tray and still covers the viewport', () => {
    const tray = { afterRow: 2, height: 40 }
    expect(rowTop(2, 100, tray)).toBe(200)
    expect(rowTop(3, 100, tray)).toBe(340)
    const w = placedWindow(20, 4, 100, 0, 250, tray)
    expect(w.span).toBe(5 * 100 + 40)
    expect(w.start).toBe(0)
    // 250px of viewport plus two rows of overscan reaches past the tray
    expect(w.end).toBeGreaterThan(8)
    // scrolled just below the tray: the first rows are skipped, and the padding math agrees
    const below = placedWindow(20, 4, 100, 340, 100, tray)
    expect(below.start).toBeLessThanOrEqual(12)
    expect(rowTop(below.start / 4, 100, tray)).toBeLessThanOrEqual(340)
  })

  it('renders everything until a row has been measured, and nothing for an empty list', () => {
    expect(gridWindow(40, 4, 0, 0, 500)).toEqual({ start: 0, end: 40, before: 0, after: 0 })
    expect(gridWindow(0, 4, 100, 0, 500)).toEqual({ start: 0, end: 0, before: 0, after: 0 })
  })
})
